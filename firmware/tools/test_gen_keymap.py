#!/usr/bin/env python3
"""
Host-side tests for tools/gen_keymap.py (Phase 3, no hardware).

    python tools/test_gen_keymap.py            # all tests
    python tools/test_gen_keymap.py -v
    python tools/test_gen_keymap.py --ref path/to/Utils    # where the Pi sources are

What is checked
  * the real sources validate clean;
  * round trip: the emitted header is parsed back (independently of the generator's data model)
    and every {type,arg1,arg2} cell of every layer, short and long, decodes to the ORIGINAL
    name; combo tables decode to the original tuples; the name tables match;
  * re-injecting the three known defects (BRIGHTNESS_*, FUNCTION_CLOSE, 9-entry L4 rows)
    reports exactly those findings and nothing else;
  * a set of negative cases (wrong context, bad spelling, bad combos, duplicate usages);
  * CLI exit codes (ok / stale / setup error) and, if a C compiler exists, that the header
    compiles with -Wall -Wextra -Werror with and without CKB_KEYMAP_WITH_NAMES.
"""
import copy
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import gen_keymap as G  # noqa: E402

REF_ARG = None


def _load():
    files = G.find_ref(REF_ARG)
    return G.load_source(files)


def _gen(src):
    rep, km = G.build(src)
    return rep, km


def _errkeys(rep):
    return sorted(f.key() for f in rep.errors)


# ------------------------------------------------------------------------------------------
# independent header parser / decoder
# ------------------------------------------------------------------------------------------
def _strip_comments(t):
    t = re.sub(r"/\*.*?\*/", "", t, flags=re.S)
    return re.sub(r"//[^\n]*", "", t)


class Header:
    def __init__(self, text):
        self.raw = text
        t = _strip_comments(text)
        self.enums = {}
        self.sym = {}
        for m in re.finditer(r"enum\s+(ckb_\w+_e)\s*\{(.*?)\};", t, re.S):
            items = re.findall(r"(CKB_\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)\s*,", m.group(2))
            self.enums[m.group(1)] = {s: int(v, 0) for s, v in items}
            self.sym.update(self.enums[m.group(1)])
        self.defs = {k: int(v) for k, v in re.findall(r"#define\s+(CKB_\w+)\s+(\d+)\b", t)}
        self.short = self._cells(t, "short")
        self.long = self._cells(t, "long")
        self.names = {c: self._names(text, c) for c in ("short", "long")}

    def val(self, tok):
        tok = tok.strip()
        return int(tok, 0) if re.fullmatch(r"(0x[0-9A-Fa-f]+|\d+)", tok) else self.sym[tok]

    def _cells(self, t, which):
        m = re.search(r"ckb_%s\[CKB_NUM_LAYERS\]\[CKB_ROWS\]\[CKB_COLS\][^=]*=\s*\{(.*?)\n\};" % which, t, re.S)
        cells = re.findall(r"\{\s*(CKB_ACT_\w+)\s*,\s*(\w+)\s*,\s*(\w+)\s*\}", m.group(1))
        return [tuple(self.val(x) for x in c) for c in cells]

    @staticmethod
    def _names(text, which):
        m = re.search(r"ckb_%s_names\[CKB_NUM_LAYERS\][^=]*=\s*\{(.*?)\n\};" % which, text, re.S)
        return re.findall(r'"([^"]*)"', m.group(1))

    def cell(self, which, layer, r, c):
        n = self.defs["CKB_ROWS"] * self.defs["CKB_COLS"]
        return getattr(self, which)[(layer - 1) * n + r * self.defs["CKB_COLS"] + c]

    def name_of(self, enum_tag, value, strip=""):
        hit = [s for s, v in self.enums[enum_tag].items() if v == value]
        assert len(hit) == 1, (enum_tag, value, hit)
        s = hit[0]
        return s[len("CKB_" + strip):] if strip else s[len("CKB_"):]

    # decode one cell back to the Pi name (written against main.py's naming, not the generator)
    def decode(self, cell):
        t, a1, a2 = cell
        act = self.name_of("ckb_act_e", t, "ACT_")
        if act == "NONE":
            return ""
        if act == "KEY":
            return self.name_of("ckb_key_e", a1, "KEY_")
        if act == "MODIFIER":
            return self.name_of("ckb_mod_e", a1, "MOD_")
        if act == "ONE_SHOT_MOD":
            return "ONE_SHOT_MODIFIER_" + self.name_of("ckb_mod_e", a1, "MOD_")
        if act == "ONE_HANDED_MOD":
            return "ONE_HANDED_" + self.name_of("ckb_mod_e", a1, "MOD_")
        tags = {"FUNCTION": "ckb_function_e", "SHORTCUT": "ckb_shortcut_e", "PRINT": "ckb_print_e",
                "SPECIAL": "ckb_special_e", "MEDIA": "ckb_media_e", "MOUSE": "ckb_mouse_e",
                "FK": "ckb_fk_e", "ACTION": "ckb_action_e"}
        if act in tags:
            return self.name_of(tags[act], a1)
        if act == "MOUSE_SPEED":
            return "MOUSE_SPEED_%02d" % a1
        if act in ("LAYER_UP", "LAYER_DOWN"):
            return act
        if act == "LAYER_GOTO":
            spell = self.name_of("ckb_lspell_e", a2, "LSPELL_")
            return "LAYER_CHANGE_%d" % a1 if spell == "NUM" else "LAYER_CHANGE_" + spell
        if act == "LAYER_TEMP":
            return "LAYER_TEMP_LAYER_UP_%02d" % a1
        if act == "DROPPED":
            return self.name_of("ckb_dropped_e", a1, "DROPPED_")
        raise AssertionError("undecodable action " + act)

    # tables of combo steps -> [(sorted mod names, key name)]
    def steps(self):
        t = _strip_comments(self.raw)
        m = re.search(r"ckb_combo_steps\[[^\]]*\][^=]*=\s*\{(.*?)\n\};", t, re.S)
        out = []
        for mods, key in re.findall(r"\{\s*([^{},]+?)\s*,\s*(CKB_KEY_\w+)\s*\}", m.group(1)):
            names = [] if mods.strip() == "0" else [self.name_of("ckb_mod_e", self.val(x), "MOD_") for x in mods.split("|")]
            out.append((sorted(names), key[len("CKB_KEY_"):]))
        return out

    def combo_slices(self, fam):
        t = _strip_comments(self.raw)
        m = re.search(r"ckb_%s_combos\[[^\]]*\][^=]*=\s*\{(.*?)\n\};" % fam, t, re.S)
        return [(int(a), int(b)) for a, b in re.findall(r"\{\s*(\d+)\s*,\s*(\d+)\s*\}", m.group(1))]

    def specials(self):
        t = _strip_comments(self.raw)
        m = re.search(r"ckb_specials\[[^\]]*\][^=]*=\s*\{(.*?)\n\};", t, re.S)
        return re.findall(r"\{\s*(CKB_SPECF_\w+)\s*,\s*(CKB_KEY_\w+)\s*,\s*(\d+)\s*\}", m.group(1))


def expected_steps(tup, mods_set):
    """Reference implementation of the Pi combo algorithm, written independently of the generator."""
    mods, steps = [], []
    for x in tup:
        if x in mods_set:
            mods.append(x)
        else:
            steps.append((sorted(mods), x))
            mods = []
    return steps


# ------------------------------------------------------------------------------------------
class RealSources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.src = _load()
        except G.SetupError as e:
            raise unittest.SkipTest(str(e))
        cls.rep, cls.km = _gen(cls.src)
        cls.text = G.emit(cls.km, cls.src) if not cls.rep.errors else None

    def test_validates_clean(self):
        self.assertEqual([str(f) for f in self.rep.errors], [])

    def test_header_is_deterministic(self):
        again = copy.deepcopy(self.src)
        self.assertEqual(self.text, G.emit(_gen(again)[1], again))

    def test_round_trip_every_cell(self):
        h = Header(self.text)
        n_layers = self.src.max_layer
        self.assertEqual(len(h.short), n_layers * G.ROWS * G.COLS)
        self.assertEqual(len(h.long), n_layers * G.ROWS * G.COLS)
        bad = []
        for n in range(1, n_layers + 1):
            for which, mp in (("short", self.src.short_map), ("long", self.src.long_map)):
                for r in range(G.ROWS):
                    for c in range(G.COLS):
                        want = mp[n]["layout"][r][c]
                        got = h.decode(h.cell(which, n, r, c))
                        if got != want:
                            bad.append((n, which, r, c, want, got))
        self.assertEqual(bad, [])

    def test_name_tables_match_sources(self):
        h = Header(self.text)
        for which, mp in (("short", self.src.short_map), ("long", self.src.long_map)):
            flat = [x for n in range(1, self.src.max_layer + 1) for row in mp[n]["layout"] for x in row]
            self.assertEqual(h.names[which], flat)

    def test_layer_constants(self):
        h = Header(self.text)
        self.assertEqual(h.defs["CKB_MAX_LAYER"], self.src.max_layer)
        self.assertEqual(h.defs["CKB_GAMING_LAYER"], self.src.gaming)
        self.assertEqual(h.defs["CKB_LAYER_CHANGE_LAYER"], self.src.layer_change)
        # aliases decode to the layer numbers main.py uses
        for n in range(1, self.src.max_layer + 1):
            for which, mp in (("short", self.src.short_map), ("long", self.src.long_map)):
                for r in range(G.ROWS):
                    for c in range(G.COLS):
                        t, a1, a2 = h.cell(which, n, r, c)
                        if h.name_of("ckb_act_e", t, "ACT_") == "LAYER_GOTO":
                            sp = h.name_of("ckb_lspell_e", a2, "LSPELL_")
                            expect = {"BASE": 1, "GAMING": self.src.gaming, "LAYER": self.src.layer_change}
                            if sp in expect:
                                self.assertEqual(a1, expect[sp])

    def test_modifier_masks_and_usages_are_distinct_types(self):
        h = Header(self.text)
        self.assertEqual(sorted(h.enums["ckb_mod_e"].values()), [1, 2, 4, 8, 16, 32, 64, 128])
        self.assertEqual(len(set(h.enums["ckb_key_e"].values())), len(h.enums["ckb_key_e"]))
        self.assertFalse(any(s.startswith("CKB_KEY_LEFT_CTRL") for s in h.enums["ckb_key_e"]))
        # the usage and mask of "the same" name must never be confused: KEY_LEFT_ALT = 0x04 is a mask,
        # while usage 0x04 is the letter A
        self.assertEqual(h.sym["CKB_MOD_LEFT_ALT"], 0x04)
        self.assertEqual(h.sym["CKB_KEY_A"], 0x04)

    def test_combos_round_trip(self):
        h = Header(self.text)
        steps = h.steps()
        for fam, table in (("function", self.src.function), ("shortcut", self.src.shortcut), ("print", self.src.print_)):
            slices = h.combo_slices(fam)
            self.assertEqual(len(slices), len(table))
            enum = {"function": "ckb_function_e", "shortcut": "ckb_shortcut_e", "print": "ckb_print_e"}[fam]
            for name, tup in table.items():
                idx = h.sym["CKB_" + name]
                self.assertEqual(h.name_of(enum, idx), name)
                first, n = slices[idx]
                self.assertEqual(steps[first:first + n], expected_steps(tup, self.src.modifier_names), name)

    def test_specials_round_trip(self):
        h = Header(self.text)
        sp = h.specials()
        self.assertEqual(len(sp), 2 + len(self.src.special))
        for name, tup in self.src.special.items():
            feat, key, count = sp[h.sym["CKB_" + name]]
            self.assertEqual(feat, "CKB_SPECF_" + tup[0])
            self.assertEqual(key, "CKB_KEY_" + (tup[1] if tup[0] == "CHANGE_TO_LAYER_01" else tup[2]))
            self.assertEqual(int(count), 0 if tup[0] == "CHANGE_TO_LAYER_01" else int(tup[1]))

    def test_media_bits_match_media_keys(self):
        h = Header(self.text)
        for c, v in self.src.media.items():
            self.assertEqual(1 << h.sym["CKB_" + c[4:]], v)

    def test_media_descriptor_bit_order_matches_media_keys(self):
        """The consumer report's bit N must be the usage media_keys.py documents for bit N (Phase 5)."""
        desc = HERE.parent / "main" / "hid_report_desc.h"
        if not desc.is_file():
            self.skipTest("main/hid_report_desc.h not found")
        found = re.findall(r"0x09,\s*0x([0-9A-Fa-f]{2}),\s*//[^\n]*?bit\s+(\d+)", desc.read_text())
        usage_by_bit = {int(b): int(u, 16) for u, b in found}
        expected = {"MEDIA_VOLUME_UP": 0xE9, "MEDIA_VOLUME_DOWN": 0xEA, "MEDIA_MUTE": 0xE2, "MEDIA_PLAY": 0xB0,
                    "MEDIA_PAUSE": 0xB1, "MEDIA_NEXT_TRACK": 0xB5, "MEDIA_PREV_TRACK": 0xB6, "MEDIA_STOP": 0xB7}
        self.assertEqual(len(usage_by_bit), 8, "could not read the 8 media usages from hid_report_desc.h")
        for name, bit in self.km.media:
            self.assertIn(name, expected, name)
            self.assertEqual(usage_by_bit[bit], expected[name], "%s: bit %d is usage 0x%02X in the descriptor" % (name, bit, usage_by_bit[bit]))

    @unittest.skipUnless(shutil.which("gcc") or shutil.which("cc"), "no host C compiler")
    def test_header_compiles(self):
        cc = shutil.which("gcc") or shutil.which("cc")
        with tempfile.TemporaryDirectory() as d:
            Path(d, "keymap_generated.h").write_text(self.text, encoding="utf-8")
            Path(d, "t.c").write_text('#include "keymap_generated.h"\n'
                                      "int main(void){ return ckb_short[0][0][0].type + ckb_long[0][0][0].type"
                                      " + ckb_combo_steps[0].key + ckb_specials[0].feature; }\n")
            for defs in ([], ["-DCKB_KEYMAP_WITH_NAMES"]):
                r = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror"]
                                   + defs + ["-fsyntax-only", "-I", d, str(Path(d, "t.c"))],
                                   capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stderr)


# ------------------------------------------------------------------------------------------
class DefectInjection(unittest.TestCase):
    """Re-create the three known defects from Section 5 of the plan and expect exactly them."""

    @classmethod
    def setUpClass(cls):
        try:
            cls.src = _load()
        except G.SetupError as e:
            raise unittest.SkipTest(str(e))

    def test_exactly_the_known_defects(self):
        s = copy.deepcopy(self.src)
        s.short_map[3]["layout"][2][5] = "BRIGHTNESS_UP"          # defect 1
        s.short_map[3]["layout"][2][8] = "BRIGHTNESS_DOWN"
        s.short_map[5]["layout"][2][1] = "FUNCTION_CLOSE"         # defect 2
        s.function.pop("FUNCTION_CLOSE", None)
        for r in range(3):                                        # defect 3
            s.short_map[4]["layout"][r] = s.short_map[4]["layout"][r][:9]
        rep, _ = _gen(s)
        self.assertEqual(_errkeys(rep), sorted([
            ("unknown-key", 3, "short", 2, 5, "BRIGHTNESS_UP"),
            ("unknown-key", 3, "short", 2, 8, "BRIGHTNESS_DOWN"),
            ("unknown-combo", 5, "short", 2, 1, "FUNCTION_CLOSE"),
            ("shape", 4, "short", 0, None, None),
            ("shape", 4, "short", 1, None, None),
            ("shape", 4, "short", 2, None, None),
        ]))

    def test_failed_build_writes_nothing(self):
        with tempfile.TemporaryDirectory() as d:
            # a reference tree with a broken layers.py
            ref = Path(d, "ref")
            files = G.find_ref(REF_ARG)
            (ref / "HIDKeyboard").mkdir(parents=True)
            (ref / "HIDMedia").mkdir()
            shutil.copy(files["combos"], ref / "combos.py")
            shutil.copy(files["keys"], ref / "HIDKeyboard" / "keyboard_keys.py")
            shutil.copy(files["media"], ref / "HIDMedia" / "media_keys.py")
            text = files["layers"].read_text().replace("'MEDIA_PLAY'", "'MEDIA_NOPE'", 1)
            (ref / "layers.py").write_text(text)
            out = Path(d, "out.h")
            rc = G.main(["--ref", str(ref), "--out", str(out), "-q"])
            self.assertEqual(rc, G.EXIT_INVALID)
            self.assertFalse(out.exists())


class Negatives(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.src = _load()
        except G.SetupError as e:
            raise unittest.SkipTest(str(e))

    def _inject(self, ctx, name):
        s = copy.deepcopy(self.src)
        if ctx == "game":
            s.long_map[s.gaming]["layout"] = copy.deepcopy(s.long_map[s.gaming]["layout"])
            s.short_map[s.gaming]["layout"][0][0] = name
        else:
            mp = s.short_map if ctx == "short" else s.long_map
            mp[1]["layout"][0][0] = name
        rep, _ = _gen(s)
        return rep

    def test_table_of_bad_names(self):
        cases = [
            ("short", "MEDIA_NOPE", "unknown-key"),
            ("long", "MEDIA_PLAY", "bad-context"),
            ("short", "LEFT_SHIFT", "bad-context"),
            ("short", "LAYER_TEMP_LAYER_UP_01", "bad-context"),
            ("long", "LAYER_TEMP_LAYER_UP_03", "unknown-name"),
            ("long", "LAYER_CHANGE_01", "bad-name"),
            ("long", "LAYER_CHANGE_FOO", "bad-name"),
            ("short", "LAYER_FOO", "unknown-name"),
            ("short", "MOUSE_SPEED_1", "bad-name"),
            ("short", "MOUSE_SPEED_09", "unknown-name"),
            ("short", "MOUSE_FLY", "unknown-name"),
            ("long", "MOUSE_MOVE_UP", "bad-context"),
            ("long", "ACTION_FOO", "unknown-name"),
            ("short", "ACTION_REBOOT", "bad-context"),
            ("short", "FK_OTHER", "unknown-name"),
            ("long", "FK_VALO", "bad-context"),
            ("long", "SPECIAL_TEST", "bad-context"),
            ("short", "SPECIAL_GRAVE", "bad-context"),
            ("short", "SPECIAL_NOPE", "unknown-combo"),
            ("short", "PRINT_LEFT_ARROW", "bad-context"),
            ("long", "SHORTCUT_SWITCH_WINDOW_TO_LEFT", "bad-context"),
            ("long", "ONE_HANDED_A", "unknown-key"),
            ("short", "ONE_HANDED_LEFT_ALT", "bad-context"),
            ("short", "NONE", "bad-name"),
            ("short", "lowercase", "bad-name"),
            ("short", "NOT_A_KEY", "unknown-key"),
            ("game", "FUNCTION_UNDO", "unknown-key"),
            ("game", "LEFT_SHIFT", "bad-context"),
            ("game", "MEDIA_PLAY", "bad-context"),
        ]
        for ctx, name, kind in cases:
            with self.subTest(ctx=ctx, name=name):
                rep = self._inject(ctx, name)
                kinds = [f.kind for f in rep.errors]
                self.assertEqual(kinds, [kind], [str(f) for f in rep.items])

    def test_good_names_in_their_context(self):
        for ctx, name in [("short", "MEDIA_PLAY"), ("long", "LEFT_SHIFT"), ("long", "LAYER_TEMP_LAYER_UP_02"),
                          ("long", "SPECIAL_GRAVE"), ("short", "SPECIAL_CAPSLOCK"), ("short", "MOUSE_SPEED_00"),
                          ("long", "ONE_SHOT_MODIFIER_LEFT_CTRL"), ("long", "PRINT_RIGHT_ARROW"),
                          ("game", "LAYER_UP"), ("game", "Q")]:
            with self.subTest(ctx=ctx, name=name):
                self.assertEqual([str(f) for f in self._inject(ctx, name).errors], [])

    def test_clamp_and_noeffect_are_warnings_not_errors(self):
        rep = self._inject("short", "LAYER_CHANGE_99")
        self.assertEqual(rep.errors, [])
        self.assertIn("clamp", [f.kind for f in rep.warnings])
        rep = self._inject("long", "SPECIAL_CAPSLOCK")
        self.assertEqual(rep.errors, [])
        self.assertIn("no-effect", [f.kind for f in rep.warnings])

    def test_bad_combos(self):
        def run(mutate):
            s = copy.deepcopy(self.src)
            mutate(s)
            return [f.kind for f in _gen(s)[0].errors]
        self.assertEqual(run(lambda s: s.function.update(FUNCTION_X=("LEFT_CTRL",))), ["bad-data"])
        self.assertEqual(run(lambda s: s.function.update(FUNCTION_X=("A", "B"))), ["bad-data"])
        self.assertEqual(run(lambda s: s.shortcut.update(SHORTCUT_X=("LEFT_CTRL", "LEFT_SHIFT"))), ["bad-data"])
        self.assertEqual(run(lambda s: s.print_.update(PRINT_X=("LEFT_SHIFT", "NOPE"))), ["unknown-key"])
        self.assertEqual(run(lambda s: s.function.update(WRONG_PREFIX=("LEFT_CTRL", "Z"))), ["bad-name"])
        self.assertEqual(run(lambda s: s.special.update(SPECIAL_X=("FLY", "A"))), ["bad-data"])
        self.assertEqual(run(lambda s: s.special.update(SPECIAL_X=("REPEAT", "0", "A"))), ["bad-data"])
        self.assertEqual(run(lambda s: s.special.update(SPECIAL_TEST=("REPEAT", "2", "A"))), ["bad-data"])

    def test_bad_constants(self):
        def run(mutate):
            s = copy.deepcopy(self.src)
            mutate(s)
            return sorted(f.kind for f in _gen(s)[0].errors)
        self.assertEqual(run(lambda s: s.keys.update(KEY_DUP=s.keys["KEY_A"])), ["bad-data"])
        self.assertEqual(run(lambda s: s.keys.update(KEY_BIG=0x1FF)), ["bad-data"])
        self.assertEqual(run(lambda s: s.keys.update(KEY_lower=0x99)), ["bad-name"])
        self.assertEqual(run(lambda s: s.media.update(KEY_MEDIA_BRIGHTNESS_UP=1 << 8)), ["bad-data"])
        self.assertEqual(run(lambda s: s.media.update(KEY_MEDIA_DUP=1 << 3)), ["bad-data"])
        self.assertEqual(run(lambda s: s.media.update(KEY_MEDIA_TWO=0b11)), ["bad-data"])
        # modifierNames names a modifier that has no KEY_ constant
        self.assertEqual(run(lambda s: s.keys.pop("KEY_LEFT_GUI")), ["bad-data"])
        # a modifier-looking constant that is not in modifierNames would be typed as a usage id
        self.assertIn("bad-data", run(lambda s: s.modifier_names.discard("RIGHT_GUI")))

    def test_bad_layer_numbers(self):
        s = copy.deepcopy(self.src)
        s.gaming = 99
        self.assertTrue(any(f.kind == "bad-data" for f in _gen(s)[0].errors))
        s = copy.deepcopy(self.src)
        del s.long_map[7]
        self.assertTrue(any(f.kind == "bad-data" for f in _gen(s)[0].errors))
        s = copy.deepcopy(self.src)
        s.short_map[2]["layout"].append([""] * 10)
        self.assertEqual([f.kind for f in _gen(s)[0].errors], ["shape"])


class Cli(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            cls.files = G.find_ref(REF_ARG)
        except G.SetupError as e:
            raise unittest.SkipTest(str(e))
        cls.ref = REF_ARG

    def _args(self, *extra):
        return (["--ref", self.ref] if self.ref else []) + list(extra)

    def test_generate_check_stale_and_setup_error(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d, "k.h")
            self.assertEqual(G.main(self._args("--out", str(out), "-q")), G.EXIT_OK)
            self.assertTrue(out.exists())
            self.assertNotIn(b"\r", out.read_bytes())
            self.assertEqual(G.main(self._args("--out", str(out), "--check", "-q")), G.EXIT_OK)
            # git on Windows may check the header out with CRLF: still up to date
            out.write_bytes(out.read_bytes().replace(b"\n", b"\r\n"))
            self.assertEqual(G.main(self._args("--out", str(out), "--check", "-q")), G.EXIT_OK)
            out.write_text(out.read_text().replace("CKB_ROWS 4", "CKB_ROWS 5"))
            self.assertEqual(G.main(self._args("--out", str(out), "--check", "-q")), G.EXIT_INVALID)
            self.assertEqual(G.main(["--ref", d, "--out", str(out)]), G.EXIT_SETUP)
            self.assertEqual(G.main(self._args("--out", str(Path(d, "v.h")), "--validate", "-q")), G.EXIT_OK)
            self.assertFalse(Path(d, "v.h").exists())


if __name__ == "__main__":
    if "--ref" in sys.argv:
        i = sys.argv.index("--ref")
        REF_ARG = sys.argv[i + 1]
        del sys.argv[i:i + 2]
    unittest.main()
