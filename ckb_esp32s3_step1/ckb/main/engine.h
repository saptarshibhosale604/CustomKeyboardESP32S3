#pragma once
// Phase 4: ESP-IDF glue around engine_core. The only module that turns matrix events into HID reports.
//
// engine_start() initialises the matrix scanner and starts the engine task:
//   matrix events -> ckb_engine_* (engine_core.c) -> keyboard reports -> FIFO -> TinyUSB (HID build)
//                                                                         \-> log lines (debug build)

void engine_start(void);
