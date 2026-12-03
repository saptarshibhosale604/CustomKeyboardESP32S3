#!/usr/bin/env python3
"""
tools/gen_keymap.py  -  Phase 3: keymap generator + validator.

Reads the Pi project's data modules (they are the single source of truth):

    layers.py                    LAYER_SHORT_MAP / LAYER_LONG_MAP, layer numbers
    combos.py                    FUNCTION/SPECIAL/PRINT/SHORTCUT combos, modifierNames
    HIDKeyboard/keyboard_keys.py KEY_* usage ids and modifier masks
    HIDMedia/media_keys.py       KEY_MEDIA_* bit masks

and writes main/keymap_generated.h: key/modifier/media/mode enums, one
{action_type, arg1, arg2} cell per key position for every layer (short and long),
and the combo tables. The ESP32-S3 MODE_USB/MODE_BT short cells are a target-specific overlay. Nothing in the C header is ever edited by hand.

Validation mirrors how main.py resolves a name (prefix dispatch, separately for
a tap = HandleLayerXRelease and a hold = HandleLayerXHold), so every cell that would
raise KeyError / IndexError / ValueError on the Pi, or silently do the wrong thing,
fails the build.  Exit codes:

    0  ok (header written / up to date)
    1  validation errors (nothing written) or --check found a stale header
    2  setup problem (reference sources not found / not importable)

usage:
    python tools/gen_keymap.py                      # validate + write main/keymap_generated.h
    python tools/gen_keymap.py --check              # validate + fail if the header is stale
    python tools/gen_keymap.py --validate           # validate only
    python tools/gen_keymap.py --ref path/to/Utils  # where the 4 source files live

Reference lookup order: --ref, $CKB_REF, <ckb>/reference/Utils, <ckb>/reference,
then a sibling checkout ../CustomKeyboard/Utils next to this repo.

Only ASCII is printed (Windows consoles).  The module has no side effects on import
so test_gen_keymap.py can drive build()/emit() with in-memory data.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import os
import re
import sys
from collections import namedtuple
from dataclasses import dataclass, field
from pathlib import Path

ROWS, COLS = 4, 10
MEDIA_REPORT_BITS = 8          # usages in the media report descriptor (hid_report_desc.h)
EXIT_OK, EXIT_INVALID, EXIT_SETUP = 0, 1, 2

IDENT = re.compile(r"[A-Z0-9_]+")
MOD_LIKE = re.compile(r"(LEFT|RIGHT)_(SHIFT|CTRL|ALT|GUI)")
LAYER_CTX = ("short", "long")

# ---- facts that live in main.py, not in the data modules (update with main.py) ------------
KNOWN_MOUSE = ["MOVE_UP", "MOVE_DOWN", "MOVE_LEFT", "MOVE_RIGHT",
               "SCROLL_UP", "SCROLL_DOWN", "SCROLL_LEFT", "SCROLL_RIGHT",
               "CLICK_LEFT", "CLICK_RIGHT"]            # mouseManager.Main() actions
MOUSE_SPEED_LEVELS = range(0, 5)                      # MouseSpeed(): 0 = default, 1..4
KNOWN_FK = ["FK_VALO"]                                # exact-match macros in main.py
KNOWN_ACTIONS = ["ACTION_REBOOT"]                     # supported on ESP (esp_restart)
DROPPED_PI_ONLY = ["ACTION_SHUTDOWN", "FUNCTION_PRINT_SSH_CMD"]   # no ESP behaviour
SPECIAL_BUILTINS = ["SPECIAL_TEST", "SPECIAL_QUIT_KEYBOARD"]
SPECIAL_FEATURES = ["TEST", "QUIT_KEYBOARD", "CHANGE_TO_LAYER_01", "REPEAT"]
LAYER_ALIASES = ["BASE", "GAMING", "LAYER"]           # LAYER_CHANGE_<alias>

# (enum name, what arg1/arg2 mean).  The value is the position in this list.
ACT_TYPES = [
    ("NONE",           "empty cell, no action"),
    ("KEY",            "arg1 = HID usage id (CKB_KEY_*)"),
    ("MODIFIER",       "arg1 = modifier mask (CKB_MOD_*); long map: held while the key is held"),
    ("ONE_SHOT_MOD",   "arg1 = modifier mask (CKB_MOD_*); ONE_SHOT_MODIFIER_*, long map"),
    ("ONE_HANDED_MOD", "arg1 = modifier mask (CKB_MOD_*); ONE_HANDED_*, long map"),
    ("FUNCTION",       "arg1 = CKB_FUNCTION_* = index into ckb_function_combos[]"),
    ("SHORTCUT",       "arg1 = CKB_SHORTCUT_* = index into ckb_shortcut_combos[]"),
    ("PRINT",          "arg1 = CKB_PRINT_* = index into ckb_print_combos[]"),
    ("SPECIAL",        "arg1 = CKB_SPECIAL_* = index into ckb_specials[]"),
    ("MEDIA",          "arg1 = CKB_MEDIA_* bit index; report mask = CKB_MEDIA_MASK(arg1)"),
    ("MOUSE",          "arg1 = CKB_MOUSE_*; short map only (press = start, release = stop)"),
    ("MOUSE_SPEED",    "arg1 = speed level 0..4; press sets it, release resets to 0 (default)"),
    ("FK",             "arg1 = CKB_FK_* (macro)"),
    ("ACTION",         "arg1 = CKB_ACTION_*; long map only"),
    ("LAYER_UP",       "layer + 1 (engine clamps to 1..CKB_MAX_LAYER)"),
    ("LAYER_DOWN",     "layer - 1 (engine clamps to 1..CKB_MAX_LAYER)"),
    ("LAYER_GOTO",     "arg1 = target layer as written (engine clamps; 0 = no-op), arg2 = CKB_LSPELL_*"),
    ("LAYER_TEMP",     "arg1 = 1 or 2 (LAYER_TEMP_LAYER_UP_01/02); long map only"),
    ("DROPPED",        "arg1 = CKB_DROPPED_*; Pi-only entry, no ESP behaviour (no-op)"),
    ("MODE",           "arg1 = CKB_MODE_USB / CKB_MODE_BT; select HID transport on tap"),
]
ACT_NAMES = [n for n, _ in ACT_TYPES]

Action = namedtuple("Action", "type a1 a2")


# =============================================================================================
# findings
# =============================================================================================
class Finding:
    __slots__ = ("sev", "kind", "layer", "ctx", "row", "col", "name", "msg")

    def __init__(self, sev, kind, msg, layer=None, ctx=None, row=None, col=None, name=None):
        self.sev, self.kind, self.msg = sev, kind, msg
        self.layer, self.ctx, self.row, self.col, self.name = layer, ctx, row, col, name

    def key(self):
        return (self.kind, self.layer, self.ctx, self.row, self.col, self.name)

    def where(self):
        parts = []
        if self.layer is not None:
            parts.append("layer %d" % self.layer)
        if self.ctx:
            parts.append(self.ctx)
        if self.row is not None and self.col is not None:
            parts.append("(row %d, col %d)" % (self.row, self.col))
        elif self.row is not None:
            parts.append("row %d" % self.row)
        if self.name:
            parts.append("'%s'" % self.name)
        return " ".join(parts) if parts else "data"

    def __str__(self):
        return "%-5s [%s] %s: %s" % (self.sev.upper(), self.kind, self.where(), self.msg)


class Report:
    def __init__(self):
        self.items = []

    def add(self, sev, kind, msg, **loc):
        self.items.append(Finding(sev, kind, msg, **loc))

    @property
    def errors(self):
        return [f for f in self.items if f.sev == "error"]

    @property
    def warnings(self):
        return [f for f in self.items if f.sev == "warn"]


class Bad(Exception):
    """A name that cannot be resolved in the given context."""

    def __init__(self, kind, msg):
        super().__init__(msg)
        self.kind, self.msg = kind, msg


class SetupError(Exception):
    pass


# =============================================================================================
# source data
# =============================================================================================
@dataclass
class Source:
    short_map: dict
    long_map: dict
    gaming: int
    layer_change: int
    max_layer: int
    function: dict
    special: dict
    print_: dict
    shortcut: dict
    modifier_names: set
    keys: dict                  # 'KEY_A' -> 0x04 (keyboard_keys.py, ints only)
    media: dict                 # 'KEY_MEDIA_PLAY' -> 1 << 3 (media_keys.py, ints only)
    digest: str = ""
    files: list = field(default_factory=list)


SOURCE_FILES = {
    "layers": ["layers.py", "Utils/layers.py"],
    "combos": ["combos.py", "Utils/combos.py"],
    "keys": ["HIDKeyboard/keyboard_keys.py", "Utils/HIDKeyboard/keyboard_keys.py", "keyboard_keys.py"],
    "media": ["HIDMedia/media_keys.py", "Utils/HIDMedia/media_keys.py", "media_keys.py"],
}


def _locate(ref: Path):
    found = {}
    for tag, rels in SOURCE_FILES.items():
        for rel in rels:
            if (ref / rel).is_file():
                found[tag] = ref / rel
                break
        else:
            return None
    return found


def find_ref(cli_ref=None):
    """Return {tag: Path} for the first reference directory that has all four files."""
    here = Path(__file__).resolve().parent
    ckb = here.parent
    cands = []
    if cli_ref:
        found = _locate(Path(cli_ref))
        if found is None:
            raise SetupError("--ref %s does not contain layers.py, combos.py, "
                             "HIDKeyboard/keyboard_keys.py and HIDMedia/media_keys.py" % cli_ref)
        return found
    if os.environ.get("CKB_REF"):
        cands.append(Path(os.environ["CKB_REF"]))
    cands += [ckb / "reference" / "Utils", ckb / "reference"]
    for up in (1, 2):
        if len(ckb.parents) > up:
            cands.append(ckb.parents[up].parent / "CustomKeyboard" / "Utils")
    for c in cands:
        found = _locate(c)
        if found:
            return found
    raise SetupError("reference sources not found; copy layers.py, combos.py, HIDKeyboard/keyboard_keys.py "
                     "and HIDMedia/media_keys.py to %s, or pass --ref / set CKB_REF" % (ckb / "reference" / "Utils"))


def _import_file(path: Path, tag: str):
    # Load by path so the Pi package __init__ files (gpiozero, HIDTransport...) are never imported.
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("ckb_ref_" + tag, str(path))
    mod = importlib.util.module_from_spec(spec)
    try:
        spec.loader.exec_module(mod)
    except Exception as e:                       # noqa: BLE001 - report any import problem
        raise SetupError("cannot import %s: %s: %s" % (path, type(e).__name__, e))
    return mod


def _int_consts(mod):
    return {k: v for k, v in vars(mod).items()
            if k.startswith("KEY_") and isinstance(v, int) and not isinstance(v, bool)}


def load_source(files: dict) -> Source:
    L = _import_file(files["layers"], "layers")
    C = _import_file(files["combos"], "combos")
    K = _import_file(files["keys"], "keys")
    M = _import_file(files["media"], "media")
    need = {"layers": ["LAYER_SHORT_MAP", "LAYER_LONG_MAP", "gamingLayerNumber",
                       "layerChangeLayerNumber", "maxLayer"],
            "combos": ["FUNCTION_COMBOS", "SPECIAL_COMBOS", "PRINT_COMBOS", "SHORTCUT_COMBOS", "modifierNames"]}
    for tag, mod in (("layers", L), ("combos", C)):
        for attr in need[tag]:
            if not hasattr(mod, attr):
                raise SetupError("%s has no %s" % (files[tag], attr))
    h = hashlib.sha256()
    for tag in ("layers", "combos", "keys", "media"):
        h.update(files[tag].read_bytes().replace(b"\r\n", b"\n"))
    return Source(
        short_map=L.LAYER_SHORT_MAP, long_map=L.LAYER_LONG_MAP,
        gaming=L.gamingLayerNumber, layer_change=L.layerChangeLayerNumber, max_layer=L.maxLayer,
        function=C.FUNCTION_COMBOS, special=C.SPECIAL_COMBOS, print_=C.PRINT_COMBOS,
        shortcut=C.SHORTCUT_COMBOS, modifier_names=set(C.modifierNames),
        keys=_int_consts(K), media=_int_consts(M),
        digest=h.hexdigest()[:16], files=[str(files[t]) for t in ("layers", "combos", "keys", "media")])


# =============================================================================================
# model
# =============================================================================================
@dataclass
class Combo:
    name: str
    steps: list                 # [(mod_names, key_name)]


@dataclass
class Special:
    name: str
    feature: str
    key: str                    # usage name or "NONE"
    count: int


@dataclass
class Layer:
    name: str
    desc: str
    short: list
    long: list


@dataclass
class Keymap:
    usages: list = field(default_factory=list)       # [(name, value)]
    mods: list = field(default_factory=list)         # [(name, mask)] ordered by mask
    media: list = field(default_factory=list)        # [(name 'MEDIA_PLAY', bit)]
    functions: list = field(default_factory=list)
    shortcuts: list = field(default_factory=list)
    prints: list = field(default_factory=list)
    specials: list = field(default_factory=list)
    layers: dict = field(default_factory=dict)       # n -> Layer


# ---- constants -------------------------------------------------------------------------------
def _build_constants(src, rep, km):
    kb = src.keys
    masks = {}
    for n in sorted(src.modifier_names):
        c = "KEY_" + n
        if c not in kb:
            rep.add("error", "bad-data", "modifierNames has %s but keyboard_keys.py defines no %s" % (n, c), name=n)
            continue
        v = kb[c]
        if v not in (1, 2, 4, 8, 16, 32, 64, 128):
            rep.add("error", "bad-data", "%s = 0x%02X is not a single-bit modifier mask" % (c, v), name=n)
            continue
        if v in masks:
            rep.add("error", "bad-data", "%s and %s share modifier mask 0x%02X" % (c, masks[v], v), name=n)
            continue
        masks[v] = c
        km.mods.append((n, v))
    km.mods.sort(key=lambda t: t[1])
    if len(masks) == len(src.modifier_names) and sorted(masks) != [1, 2, 4, 8, 16, 32, 64, 128]:
        rep.add("error", "bad-data", "modifierNames must cover all 8 modifier bits, has %d" % len(masks))

    seen = {}
    for c, v in kb.items():
        n = c[4:]
        if n in src.modifier_names:
            continue
        if MOD_LIKE.fullmatch(n):
            rep.add("error", "bad-data", "%s looks like a modifier but is not in modifierNames "
                    "(it would be typed as a usage id)" % c, name=n)
            continue
        if not n or not IDENT.fullmatch(n):
            rep.add("error", "bad-name", "%s is not a valid C identifier suffix (A-Z 0-9 _)" % c, name=n)
            continue
        if not 0 <= v <= 0xFF:
            rep.add("error", "bad-data", "%s = %d does not fit a usage byte" % (c, v), name=n)
            continue
        if v in seen:
            rep.add("error", "bad-data", "%s and %s have the same usage 0x%02X; a name could not round-trip"
                    % (c, seen[v], v), name=n)
            continue
        seen[v] = c
        km.usages.append((n, v))

    bits = {}
    for c, v in src.media.items():
        n = c[4:]
        if not c.startswith("KEY_MEDIA_"):
            rep.add("error", "bad-name", "media_keys.py constant %s must start with KEY_MEDIA_" % c, name=n)
            continue
        if c in kb:
            rep.add("error", "bad-data", "%s is defined in both keyboard_keys.py and media_keys.py" % c, name=n)
            continue
        if v <= 0 or v & (v - 1):
            rep.add("error", "bad-data", "%s = 0x%X is not a single-bit mask" % (c, v), name=n)
            continue
        bit = v.bit_length() - 1
        if bit >= MEDIA_REPORT_BITS:
            rep.add("error", "bad-data", "%s uses bit %d but the media report descriptor only has %d usages "
                    "(extend hid_report_desc.h first)" % (c, bit, MEDIA_REPORT_BITS), name=n)
            continue
        if bit in bits:
            rep.add("error", "bad-data", "%s and %s both use media bit %d" % (c, bits[bit], bit), name=n)
            continue
        bits[bit] = c
        km.media.append((n, bit))


# ---- combos ----------------------------------------------------------------------------------
def _key_ok(name, km, src):
    return any(n == name for n, _ in km.usages) and name not in src.modifier_names


def _sequence(name, tup, km, src, rep, function_style):
    """Pi algorithm for FUNCTION/SHORTCUT/PRINT: modifiers accumulate, each non-modifier key
    is tapped with the accumulated modifiers, then the accumulator is cleared."""
    if not isinstance(tup, (tuple, list)) or not tup:
        rep.add("error", "bad-data", "combo must be a non-empty tuple", name=name)
        return None
    if function_style:
        if len(tup) != 2:
            rep.add("error", "bad-data", "FUNCTION_COMBOS entries are (modifier, key); main.py unpacks exactly 2 "
                    "values, got %d" % len(tup), name=name)
            return None
        if tup[0] not in src.modifier_names:
            rep.add("error", "bad-data", "first element '%s' is not in modifierNames" % tup[0], name=name)
            return None
    steps, mods, ok = [], [], True
    for el in tup:
        if el in src.modifier_names:
            mods.append(el)
        elif _key_ok(el, km, src):
            steps.append((list(mods), el))
            mods = []
        else:
            rep.add("error", "unknown-key", "'%s' is neither a modifier name nor a KEY_%s in keyboard_keys.py "
                    "(Pi: KeyError)" % (el, el), name=name)
            ok = False
    if ok and mods:
        rep.add("error", "bad-data", "trailing modifier(s) %s with no key after them are never sent" % mods, name=name)
        ok = False
    if ok and not steps:
        rep.add("error", "bad-data", "combo has no key to send", name=name)
        ok = False
    return Combo(name, steps) if ok else None


def _build_combos(src, rep, km):
    for table, prefix, out, fstyle in ((src.function, "FUNCTION_", km.functions, True),
                                       (src.shortcut, "SHORTCUT_", km.shortcuts, False),
                                       (src.print_, "PRINT_", km.prints, False)):
        for name, tup in table.items():
            if not name.startswith(prefix) or not IDENT.fullmatch(name):
                rep.add("error", "bad-name", "key must be an identifier starting with %s" % prefix, name=name)
                continue
            c = _sequence(name, tup, km, src, rep, fstyle)
            if c:
                out.append(c)
    km.specials.append(Special("SPECIAL_TEST", "TEST", "NONE", 0))
    km.specials.append(Special("SPECIAL_QUIT_KEYBOARD", "QUIT_KEYBOARD", "NONE", 0))
    for name, tup in src.special.items():
        if not name.startswith("SPECIAL_") or not IDENT.fullmatch(name):
            rep.add("error", "bad-name", "key must be an identifier starting with SPECIAL_", name=name)
            continue
        if name in SPECIAL_BUILTINS:
            rep.add("error", "bad-data", "name is handled directly by main.py and cannot be a combo", name=name)
            continue
        if not isinstance(tup, (tuple, list)) or not tup:
            rep.add("error", "bad-data", "combo must be a non-empty tuple", name=name)
            continue
        feat = tup[0]
        if feat == "CHANGE_TO_LAYER_01" and len(tup) == 2:
            key, count = tup[1], 0
        elif feat == "REPEAT" and len(tup) == 3 and str(tup[1]).isdigit() and 1 <= int(tup[1]) <= 255:
            key, count = tup[2], int(tup[1])
        else:
            rep.add("error", "bad-data", "unsupported SPECIAL combo %r (known: ('CHANGE_TO_LAYER_01', key), "
                    "('REPEAT', count, key))" % (tuple(tup),), name=name)
            continue
        if not _key_ok(key, km, src):
            rep.add("error", "unknown-key", "'%s' is not a KEY_%s in keyboard_keys.py (Pi: KeyError)" % (key, key),
                    name=name)
            continue
        km.specials.append(Special(name, feat, key, count))


# ---- name resolution (mirrors main.py's prefix dispatch) -----------------------------------------
def _layer_action(name, ctx, src, notes):
    if name == "LAYER_UP":
        return Action("LAYER_UP", 0, 0)
    if name == "LAYER_DOWN":
        return Action("LAYER_DOWN", 0, 0)
    if name.startswith("LAYER_TEMP_LAYER_UP_"):
        if ctx != "long":
            raise Bad("bad-context", "LAYER_TEMP_* is only handled by the hold handler; as a tap the Pi falls "
                      "through to keyMap and raises KeyError")
        tail = name[len("LAYER_TEMP_LAYER_UP_"):]
        if tail not in ("01", "02"):
            raise Bad("unknown-name", "only LAYER_TEMP_LAYER_UP_01 / _02 exist (Pi: UnboundLocalError)")
        return Action("LAYER_TEMP", int(tail), 0)
    if name.startswith("LAYER_CHANGE_"):
        tail = name[len("LAYER_CHANGE_"):]
        if tail in LAYER_ALIASES:
            target = {"BASE": 1, "GAMING": src.gaming, "LAYER": src.layer_change}[tail]
            return Action("LAYER_GOTO", target, "CKB_LSPELL_" + tail)
        if not tail.isdigit() or str(int(tail)) != tail:
            raise Bad("bad-name", "LAYER_CHANGE_ suffix must be BASE/GAMING/LAYER or a plain number "
                      "without leading zeros (Pi: int(...) raises ValueError otherwise)")
        n = int(tail)
        if n == 0:
            notes.append(("no-effect", "LAYER_CHANGE_0 does nothing (SwitchLayer treats 0 as 'no target')"))
        elif n > src.max_layer:
            notes.append(("clamp", "targets layer %d but maxLayer is %d; the Pi clamps to %d, so does the engine"
                          % (n, src.max_layer, src.max_layer)))
        return Action("LAYER_GOTO", n, "CKB_LSPELL_NUM")
    raise Bad("unknown-name", "unknown LAYER_ name (Pi: falls through to keyMap and raises KeyError)")


def _plain(name, ctx, km, src):
    if name in src.modifier_names:
        if ctx == "long":
            return Action("MODIFIER", "CKB_MOD_" + name, 0)
        raise Bad("bad-context", "modifier name %s outside a long map would be sent as a usage id "
                  "(its mask value, not a key); modifiers are only held from long maps" % name)
    if any(n == name for n, _ in km.usages):
        return Action("KEY", "CKB_KEY_" + name, 0)
    if "KEY_" + name in src.media:
        raise Bad("bad-context", "media bit mask would be typed as a keyboard usage; use a MEDIA_ name in a short map")
    raise Bad("unknown-key", "no KEY_%s in keyboard_keys.py / media_keys.py (Pi: KeyError)" % name)


def _need_ctx(name, ctx, allowed, why):
    if ctx not in allowed:
        raise Bad("bad-context", "%s is not handled in a %s cell: %s" % (name, ctx, why))


def resolve(name, ctx, km, src, notes):
    """ctx: 'short' (tap), 'long' (hold) or 'game' (gaming layer, GetActiveKey/UpdateKeyboardGamingLayer)."""
    if name == "":
        return Action("NONE", 0, 0)
    if not isinstance(name, str) or not IDENT.fullmatch(name):
        raise Bad("bad-name", "not an identifier (A-Z 0-9 _)")
    if name == "NONE":
        raise Bad("bad-name", "'NONE' would send usage 0; use '' for an empty cell")

    if ctx == "game":
        if name in ("LAYER_UP", "LAYER_DOWN"):
            return Action(name, 0, 0)
        try:
            return _plain(name, "game", km, src)
        except Bad as b:
            raise Bad(b.kind, "gaming layer only supports plain keys and LAYER_UP/DOWN: " + b.msg)

    if name in ("MODE_USB", "MODE_BT"):
        _need_ctx(name, ctx, ("short",), "transport mode selection is a tap action")
        return Action("MODE", "CKB_" + name, 0)

    if name.startswith("LAYER_"):
        return _layer_action(name, ctx, src, notes)

    if name.startswith("FUNCTION_"):
        if name == "FUNCTION_PRINT_SSH_CMD" and ctx == "long":
            notes.append(("pi-only", "types the Pi's ssh command (Pi sockets); no ESP behaviour, compiled as a no-op"))
            return Action("DROPPED", "CKB_DROPPED_" + name, 0)
        if name not in src.function:
            raise Bad("unknown-combo", "not in FUNCTION_COMBOS (Pi: %s)" % (
                "KeyError on tap" if ctx == "short" else "silently does nothing on hold"))
        return Action("FUNCTION", "CKB_" + name, 0)

    if name.startswith("ACTION_"):
        _need_ctx(name, ctx, ("long",), "the Pi only handles ACTION_ in the hold handler")
        if name in KNOWN_ACTIONS:
            return Action("ACTION", "CKB_" + name, 0)
        if name in DROPPED_PI_ONLY:
            notes.append(("pi-only", "powers off the Raspberry Pi; no ESP behaviour, compiled as a no-op"))
            return Action("DROPPED", "CKB_DROPPED_" + name, 0)
        raise Bad("unknown-name", "unknown ACTION_ (Pi: silently does nothing)")

    if name.startswith("SPECIAL_"):
        if name == "SPECIAL_TEST":
            _need_ctx(name, ctx, ("short",), "the Pi only handles SPECIAL_TEST on tap (hold: KeyError)")
            return Action("SPECIAL", "CKB_SPECIAL_TEST", 0)
        if name == "SPECIAL_QUIT_KEYBOARD":
            notes.append(("pi-only", "exits the Pi python script; no ESP equivalent yet (Phase 7 decides keep/drop)"))
            return Action("SPECIAL", "CKB_SPECIAL_QUIT_KEYBOARD", 0)
        sp = next((s for s in km.specials if s.name == name), None)
        if sp is None:
            if name in src.special:
                raise Bad("bad-data", "its SPECIAL_COMBOS entry is invalid (see the other error)")
            raise Bad("unknown-combo", "not in SPECIAL_COMBOS (Pi: KeyError)")
        if sp.feature == "REPEAT" and ctx == "short":
            raise Bad("bad-context", "a REPEAT combo is a 3-tuple; the tap handler unpacks 2 values (Pi: ValueError)")
        if sp.feature == "CHANGE_TO_LAYER_01" and ctx == "long":
            notes.append(("no-effect", "the hold handler only runs REPEAT combos; this does nothing on hold"))
        return Action("SPECIAL", "CKB_" + name, 0)

    if name.startswith("MOUSE_"):
        _need_ctx(name, ctx, ("short",), "mouse keys are only read from the short map (hold ignores them)")
        if name.startswith("MOUSE_SPEED_"):
            tail = name[len("MOUSE_SPEED_"):]
            if not tail.isdigit() or "%02d" % int(tail) != tail:
                raise Bad("bad-name", "write the speed as two digits, e.g. MOUSE_SPEED_01 (canonical spelling)")
            if int(tail) not in MOUSE_SPEED_LEVELS:
                raise Bad("unknown-name", "speed level %s is not 0..4 (Pi: silently ignored)" % tail)
            return Action("MOUSE_SPEED", int(tail), 0)
        if name[len("MOUSE_"):] in KNOWN_MOUSE:
            return Action("MOUSE", "CKB_" + name, 0)
        raise Bad("unknown-name", "unknown mouse action (Pi: silently ignored)")

    if name.startswith("MEDIA_"):
        _need_ctx(name, ctx, ("short",), "in a long map the Pi would type usage id of the media mask as a key")
        if "KEY_" + name not in src.media:
            raise Bad("unknown-key", "no KEY_%s in media_keys.py (Pi: KeyError)" % name)
        return Action("MEDIA", "CKB_" + name, 0)

    if name.startswith("SHORTCUT_"):
        _need_ctx(name, ctx, ("short",), "the Pi only handles SHORTCUT_ on tap (hold: KeyError)")
        if name not in src.shortcut:
            raise Bad("unknown-combo", "not in SHORTCUT_COMBOS (Pi: KeyError)")
        return Action("SHORTCUT", "CKB_" + name, 0)

    if name.startswith("PRINT_"):
        _need_ctx(name, ctx, ("long",), "the Pi only handles PRINT_ in the hold handler (tap: KeyError)")
        if name not in src.print_:
            raise Bad("unknown-combo", "not in PRINT_COMBOS (Pi: KeyError)")
        return Action("PRINT", "CKB_" + name, 0)

    if name.startswith("ONE_SHOT_MODIFIER_") or name.startswith("ONE_HANDED_"):
        pfx = "ONE_SHOT_MODIFIER_" if name.startswith("ONE_SHOT") else "ONE_HANDED_"
        _need_ctx(name, ctx, ("long",), "the Pi only handles %s* in the hold handler" % pfx)
        mod = name[len(pfx):]
        if mod not in src.modifier_names:
            raise Bad("unknown-key", "'%s' is not a modifier name (modifierNames)" % mod)
        return Action("ONE_SHOT_MOD" if pfx.startswith("ONE_SHOT") else "ONE_HANDED_MOD", "CKB_MOD_" + mod, 0)

    if name.startswith("FK_"):
        _need_ctx(name, ctx, ("short",), "the Pi only handles FK_ macros on tap")
        if name in KNOWN_FK:
            notes.append(("macro", "multi-second macro with blocking sleeps on the Pi; Phase 7 turns it into timed steps"))
            return Action("FK", "CKB_" + name, 0)
        raise Bad("unknown-name", "only exact FK_ macros known to main.py are allowed (%s)" % ", ".join(KNOWN_FK))

    return _plain(name, ctx, km, src)


# ---- layers ----------------------------------------------------------------------------------
def _build_layers(src, rep, km):
    n_short, n_long = set(src.short_map), set(src.long_map)
    want = set(range(1, src.max_layer + 1))
    if n_short != want:
        rep.add("error", "bad-data", "LAYER_SHORT_MAP keys %s must be exactly 1..maxLayer (%d)"
                % (sorted(n_short), src.max_layer))
    if n_long != want:
        rep.add("error", "bad-data", "LAYER_LONG_MAP keys %s must be exactly 1..maxLayer (%d)"
                % (sorted(n_long), src.max_layer))
    for label, n in (("gamingLayerNumber", src.gaming), ("layerChangeLayerNumber", src.layer_change)):
        if n not in want:
            rep.add("error", "bad-data", "%s = %s is outside 1..maxLayer" % (label, n))
    if src.gaming == src.layer_change:
        rep.add("error", "bad-data", "gamingLayerNumber and layerChangeLayerNumber must differ")

    for n in sorted(n_short & n_long):
        grids = {}
        for ctx, mp in (("short", src.short_map), ("long", src.long_map)):
            entry = mp[n]
            layout = entry.get("layout") if isinstance(entry, dict) else None
            if not isinstance(layout, (list, tuple)):
                rep.add("error", "shape", "layer has no 'layout' list", layer=n, ctx=ctx)
                layout = []
            if len(layout) != ROWS:
                rep.add("error", "shape", "layout has %d rows, expected %d" % (len(layout), ROWS), layer=n, ctx=ctx)
            grid = [[None] * COLS for _ in range(ROWS)]
            rctx = "game" if n == src.gaming else ctx
            for r, row in enumerate(layout[:ROWS]):
                if not isinstance(row, (list, tuple)) or len(row) != COLS:
                    got = len(row) if isinstance(row, (list, tuple)) else "no list"
                    rep.add("error", "shape", "row has %s entries, expected %d%s" % (
                        got, COLS, " (Pi: IndexError when the missing column is pressed)"
                        if isinstance(row, (list, tuple)) and len(row) < COLS else ""), layer=n, ctx=ctx, row=r)
                if not isinstance(row, (list, tuple)):
                    continue
                for c, name in enumerate(row[:COLS]):
                    notes = []
                    try:
                        grid[r][c] = resolve(name, rctx, km, src, notes)
                    except Bad as b:
                        rep.add("error", b.kind, b.msg, layer=n, ctx=ctx, row=r, col=c, name=name)
                    for kind, msg in notes:
                        rep.add("warn", kind, msg, layer=n, ctx=ctx, row=r, col=c, name=name)
            grids[ctx] = grid
        sm, lm = src.short_map[n], src.long_map[n]
        km.layers[n] = Layer(str(sm.get("name", "")) if isinstance(sm, dict) else "",
                             str(sm.get("description", "")) if isinstance(sm, dict) else "",
                             grids["short"], grids["long"])
        if n == src.gaming:
            blanks = sum(1 for row in src.short_map[n].get("layout", []) for x in row if x == "")
            if blanks:
                rep.add("warn", "blank-gaming", "%d blank cells; on the Pi pressing one raises KeyError "
                        "(keyMap['KEY_']). The engine must treat them as no-ops." % blanks, layer=n, ctx="short")
        else:
            # long cells under a short MOUSE_ key are never consulted by the hold handler
            for r in range(ROWS):
                for c in range(COLS):
                    s, l = km.layers[n].short[r][c], km.layers[n].long[r][c]
                    if s and s.type in ("MOUSE", "MOUSE_SPEED") and l and l.type != "NONE":
                        rep.add("warn", "dead-cell", "long cell is never used: the short key is a MOUSE_ key",
                                layer=n, ctx="long", row=r, col=c, name=src.long_map[n]["layout"][r][c])


def build(src: Source):
    """Validate the source data. Returns (Report, Keymap)."""
    rep, km = Report(), Keymap()
    _build_constants(src, rep, km)
    _build_combos(src, rep, km)
    # ESP32-S3 transport controls are target-specific additions to Layer 7. Keep
    # the Raspberry Pi reference files untouched and reserve these two cells.
    layer = src.layer_change
    entry = src.short_map.get(layer)
    layout = entry.get("layout") if isinstance(entry, dict) else None
    if (isinstance(layout, (list, tuple)) and len(layout) > 1
            and isinstance(layout[1], (list, tuple)) and len(layout[1]) >= 2):
        overlay = [list(row) if isinstance(row, (list, tuple)) else row for row in layout]
        overlay[1][0] = "MODE_USB"
        overlay[1][1] = "MODE_BT"
        entry["layout"] = overlay
    _build_layers(src, rep, km)
    return rep, km


# =============================================================================================
# C emitter
# =============================================================================================
def _cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def _enum(w, tag, items, doc=None):
    """items: [(symbol, value, comment|None)] -> enum with explicit values."""
    if doc:
        w("// " + doc)
    w("enum %s {" % tag)
    for sym, val, com in items:
        v = ("0x%02X" % val) if isinstance(val, int) and tag in ("ckb_key_e", "ckb_mod_e") else str(val)
        w("    %s = %s,%s" % (sym, v, ("  // " + com) if com else ""))
    w("};")
    w("")


def _mods_expr(mods):
    return " | ".join("CKB_MOD_" + m for m in mods) if mods else "0"


def emit(km: Keymap, src: Source) -> str:
    L = []
    w = L.append
    nl = src.max_layer

    w("// GENERATED by tools/gen_keymap.py - do not edit by hand.")
    w("// Source of truth (Pi project): layers.py, combos.py, keyboard_keys.py, media_keys.py")
    w("// source digest (sha256, newlines normalised): %s" % src.digest)
    w("//")
    w("// Every key position of every layer is one ckb_cell_t = {action_type, arg1, arg2}.")
    w("// Include this header from ONE .c file (engine.c); the tables are static const.")
    w("// Define CKB_KEYMAP_WITH_NAMES for the original name strings (debug logs only).")
    w("#pragma once")
    w("#include <stdint.h>")
    w("")
    w("#ifdef __GNUC__")
    w("#define CKB_KM_UNUSED __attribute__((unused))")
    w("#else")
    w("#define CKB_KM_UNUSED")
    w("#endif")
    w("")
    w("#define CKB_ROWS %d" % ROWS)
    w("#define CKB_COLS %d" % COLS)
    w("#define CKB_NUM_LAYERS %d" % nl)
    w("#define CKB_MAX_LAYER %d              // maxLayer: LAYER_* targets are clamped to 1..CKB_MAX_LAYER" % src.max_layer)
    w("#define CKB_GAMING_LAYER %d           // gamingLayerNumber: tap/hold split is off, short map only" % src.gaming)
    w("#define CKB_LAYER_CHANGE_LAYER %d     // layerChangeLayerNumber" % src.layer_change)
    w("#define CKB_LAYER_INDEX(n) ((n) - 1)  // layer number (1..CKB_MAX_LAYER) -> table index")
    w("")

    _enum(w, "ckb_act_e", [("CKB_ACT_" + n, i, d) for i, (n, d) in enumerate(ACT_TYPES)],
          "action_type of a cell; arg1/arg2 depend on it")
    w("// Modifier MASKS (bits of the modifier byte). Never mix them with the usage ids below.")
    _enum(w, "ckb_mod_e", [("CKB_MOD_" + n, v, None) for n, v in km.mods])
    w("// HID keyboard USAGE ids (what goes into the 6 key slots).")
    _enum(w, "ckb_key_e", [("CKB_KEY_" + n, v, None) for n, v in km.usages])
    w("// Media keys: bit index in the 16-bit consumer report (see hid_report_desc.h).")
    _enum(w, "ckb_media_e", [("CKB_" + n, b, None) for n, b in km.media])
    w("#define CKB_MEDIA_MASK(bit) ((uint16_t)(1u << (bit)))")
    w("")
    _enum(w, "ckb_mouse_e", [("CKB_MOUSE_" + n, i, None) for i, n in enumerate(KNOWN_MOUSE)])
    _enum(w, "ckb_fk_e", [("CKB_" + n, i, None) for i, n in enumerate(KNOWN_FK)])
    _enum(w, "ckb_action_e", [("CKB_" + n, i, None) for i, n in enumerate(KNOWN_ACTIONS)])
    _enum(w, "ckb_mode_e", [("CKB_MODE_USB", 0, "USB HID (default)"), ("CKB_MODE_BT", 1, "Bluetooth Low Energy HID")])
    _enum(w, "ckb_dropped_e", [("CKB_DROPPED_" + n, i, None) for i, n in enumerate(DROPPED_PI_ONLY)],
          "Pi-only entries: kept in the tables so names round-trip, no-ops on the ESP")
    _enum(w, "ckb_lspell_e", [("CKB_LSPELL_NUM", 0, "LAYER_CHANGE_<n>")] +
          [("CKB_LSPELL_" + a, i + 1, "LAYER_CHANGE_" + a + " (arg1 already holds the layer number)")
           for i, a in enumerate(LAYER_ALIASES)], "how a LAYER_GOTO was spelled (arg2); informational")
    _enum(w, "ckb_specf_e", [("CKB_SPECF_" + n, i, None) for i, n in enumerate(SPECIAL_FEATURES)],
          "SPECIAL feature. CHANGE_TO_LAYER_01: tap key, then SwitchLayer(-1) (that is what the Pi does)")
    _enum(w, "ckb_special_e", [("CKB_" + s.name, i, None) for i, s in enumerate(km.specials)])
    _enum(w, "ckb_function_e", [("CKB_" + c.name, i, None) for i, c in enumerate(km.functions)])
    _enum(w, "ckb_shortcut_e", [("CKB_" + c.name, i, None) for i, c in enumerate(km.shortcuts)])
    _enum(w, "ckb_print_e", [("CKB_" + c.name, i, None) for i, c in enumerate(km.prints)])

    w("typedef struct { uint8_t type, arg1, arg2; } ckb_cell_t;        // action_type, arg1, arg2")
    w("// One tap of a combo. Step 0 of a sequence is OR-ed with the live activeModifiers (as main.py does).")
    w("typedef struct { uint8_t mods, key; } ckb_step_t;               // mods = CKB_MOD_* mask, key = CKB_KEY_*")
    w("typedef struct { uint8_t first_step, nsteps; } ckb_combo_t;     // slice of ckb_combo_steps[]")
    w("typedef struct { uint8_t feature, key, count; } ckb_special_t;  // CKB_SPECF_*, CKB_KEY_*, repeat count")
    w("")

    steps, slices = [], {}
    for fam, combos in (("function", km.functions), ("shortcut", km.shortcuts), ("print", km.prints)):
        slices[fam] = []
        for c in combos:
            slices[fam].append((len(steps), len(c.steps), c.name))
            for mods, key in c.steps:
                steps.append((_mods_expr(mods), "CKB_KEY_" + key, c.name))
    w("#define CKB_NUM_COMBO_STEPS %d" % len(steps))
    w("#define CKB_NUM_FUNCTION_COMBOS %d" % len(km.functions))
    w("#define CKB_NUM_SHORTCUT_COMBOS %d" % len(km.shortcuts))
    w("#define CKB_NUM_PRINT_COMBOS %d" % len(km.prints))
    w("#define CKB_NUM_SPECIALS %d" % len(km.specials))
    w("")
    w("static const ckb_step_t ckb_combo_steps[CKB_NUM_COMBO_STEPS] CKB_KM_UNUSED = {")
    for mods, key, nm in steps:
        w("    {%s, %s},  /* %s */" % (mods, key, nm))
    w("};")
    w("")
    for fam in ("function", "shortcut", "print"):
        w("static const ckb_combo_t ckb_%s_combos[CKB_NUM_%s_COMBOS] CKB_KM_UNUSED = {" % (fam, fam.upper()))
        for first, n, nm in slices[fam]:
            w("    {%d, %d},  /* %s */" % (first, n, nm))
        w("};")
        w("")
    w("static const ckb_special_t ckb_specials[CKB_NUM_SPECIALS] CKB_KM_UNUSED = {")
    for s in km.specials:
        w("    {CKB_SPECF_%s, CKB_KEY_%s, %d},  /* %s */" % (s.feature, s.key, s.count, s.name))
    w("};")
    w("")

    def cell(a):
        return "{CKB_ACT_%s, %s, %s}" % (a.type, a.a1, a.a2)

    for ctx in LAYER_CTX:
        w("// %s map: %s" % (ctx, "tap, fires on release" if ctx == "short"
                             else "hold >= longPressTime (gaming layer: unused, copy of the short map)"))
        w("static const ckb_cell_t ckb_%s[CKB_NUM_LAYERS][CKB_ROWS][CKB_COLS] CKB_KM_UNUSED = {" % ctx)
        for n in range(1, nl + 1):
            lay = km.layers[n]
            grid = lay.short if ctx == "short" else lay.long
            names = (src.short_map if ctx == "short" else src.long_map)[n]["layout"]
            w("    [%d] = { /* layer %d: %s */" % (n - 1, n, lay.name or "-"))
            for r in range(ROWS):
                w("        { /* row %d */" % r)
                for c in range(COLS):
                    w("            %s,  /* %s */" % (cell(grid[r][c]), names[r][c] or "-"))
                w("        },")
            w("    },")
        w("};")
        w("")

    w("#ifdef CKB_KEYMAP_WITH_NAMES")
    w("// Original names, for logging only (not needed at run time).")
    for ctx in LAYER_CTX:
        w("static const char *const ckb_%s_names[CKB_NUM_LAYERS][CKB_ROWS][CKB_COLS] CKB_KM_UNUSED = {" % ctx)
        for n in range(1, nl + 1):
            names = (src.short_map if ctx == "short" else src.long_map)[n]["layout"]
            w("    [%d] = {" % (n - 1))
            for r in range(ROWS):
                w("        { " + ", ".join(_cstr(x) for x in names[r]) + " },")
            w("    },")
        w("};")
        w("")
    w("static const struct { const char *name, *description; } ckb_layer_info[CKB_NUM_LAYERS] CKB_KM_UNUSED = {")
    for n in range(1, nl + 1):
        w("    {%s, %s}," % (_cstr(km.layers[n].name), _cstr(km.layers[n].desc)))
    w("};")
    for fam, combos in (("function", km.functions), ("shortcut", km.shortcuts), ("print", km.prints)):
        w("static const char *const ckb_%s_names[] CKB_KM_UNUSED = { %s };" % (
            fam, ", ".join(_cstr(c.name) for c in combos)))
    w("static const char *const ckb_special_names[] CKB_KM_UNUSED = { %s };" % ", ".join(_cstr(s.name) for s in km.specials))
    w("#endif  // CKB_KEYMAP_WITH_NAMES")
    w("")
    w('_Static_assert(sizeof(ckb_cell_t) == 3, "ckb_cell_t must stay 3 bytes");')
    w('_Static_assert(CKB_NUM_LAYERS == CKB_MAX_LAYER, "layer tables cover layers 1..maxLayer");')
    w('_Static_assert(CKB_GAMING_LAYER >= 1 && CKB_GAMING_LAYER <= CKB_MAX_LAYER, "gaming layer in range");')
    w('_Static_assert(CKB_LAYER_CHANGE_LAYER >= 1 && CKB_LAYER_CHANGE_LAYER <= CKB_MAX_LAYER, "layer-change layer in range");')
    w('_Static_assert(CKB_NUM_COMBO_STEPS <= 255, "combo step index must fit a byte");')
    w("")
    return "\n".join(L)


# =============================================================================================
# CLI
# =============================================================================================
def _norm(text):
    return text.replace("\r\n", "\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description="Generate and validate main/keymap_generated.h")
    ap.add_argument("--ref", help="directory with layers.py, combos.py, HIDKeyboard/, HIDMedia/ (the Pi Utils dir)")
    ap.add_argument("--out", help="output header (default: <ckb>/main/keymap_generated.h)")
    ap.add_argument("--check", action="store_true", help="validate and fail if the header on disk is stale; write nothing")
    ap.add_argument("--validate", action="store_true", help="validate only, write nothing")
    ap.add_argument("-q", "--quiet", action="store_true", help="do not print warnings")
    args = ap.parse_args(argv)

    out = Path(args.out) if args.out else Path(__file__).resolve().parent.parent / "main" / "keymap_generated.h"
    try:
        files = find_ref(args.ref)
        src = load_source(files)
    except SetupError as e:
        print("gen_keymap: SETUP ERROR: %s" % e)
        return EXIT_SETUP
    for tag in ("layers", "combos", "keys", "media"):
        print("ckb-keymap-source: %s" % files[tag])

    rep, km = build(src)
    for f in rep.errors:
        print(f)
    if not args.quiet:
        for f in rep.warnings:
            print(f)
    if rep.errors:
        print("gen_keymap: FAILED with %d error(s), %d warning(s); nothing written" % (len(rep.errors), len(rep.warnings)))
        return EXIT_INVALID

    text = emit(km, src)
    ncells = sum(ROWS * COLS for _ in km.layers) * 2
    summary = "%d layers, %d cells, %d usages, %d function / %d shortcut / %d print / %d special combos" % (
        len(km.layers), ncells, len(km.usages), len(km.functions), len(km.shortcuts), len(km.prints), len(km.specials))
    if args.validate:
        print("gen_keymap: OK (validate only): %s, %d warning(s)" % (summary, len(rep.warnings)))
        return EXIT_OK
    current = _norm(out.read_text(encoding="utf-8")) if out.is_file() else None
    if args.check:
        if current != text:
            print("gen_keymap: STALE: %s does not match the sources; run: python tools/gen_keymap.py" % out)
            return EXIT_INVALID
        print("gen_keymap: OK (header is up to date): %s" % summary)
        return EXIT_OK
    if current == text:
        print("gen_keymap: OK, %s unchanged: %s, %d warning(s)" % (out.name, summary, len(rep.warnings)))
    else:
        out.parent.mkdir(parents=True, exist_ok=True)
        with open(out, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
        print("gen_keymap: OK, wrote %s: %s, %d warning(s)" % (out, summary, len(rep.warnings)))
    return EXIT_OK


if __name__ == "__main__":
    sys.exit(main())
