#pragma once
#include <stdint.h>

// Original remote FAN ON confirmed by user; capture_sequence=9, 2026-10-08.
// Source: analytics/results/ir-fan-on-validation-20261008-0211/capture/captures.jsonl
// COOLIX 24-bit 0xB23FE4, Fan mode / Max fan as decoded; full received envelope.
// Microseconds from resultToSourceCode, not rawbuf ticks; two frames already included.
// uint16 little-endian SHA-256: e4794b61d3b4ed9a6e88799e970e0d15dea6d118a96ac430bad0743d492a68de
constexpr uint16_t IR_RAW_FAN_ON_TIMINGS_US[] = {
    4356, 4474, 498, 1660, 498, 580, 496, 1660, 498, 1660, 520, 556,
    522, 558, 520, 1636, 498, 580, 498, 580, 520, 1636, 520, 558,
    522, 556, 522, 1636, 498, 1660, 498, 582, 496, 1660, 520, 560,
    522, 556, 520, 1638, 496, 1660, 520, 1638, 522, 1636, 520, 1638,
    496, 1660, 520, 1638, 522, 1636, 520, 558, 522, 558, 496, 582,
    522, 558, 496, 604, 498, 558, 520, 1640, 520, 1638, 518, 1638,
    520, 560, 520, 558, 520, 1638, 518, 582, 498, 560, 518, 558,
    518, 582, 498, 582, 498, 1638, 518, 1642, 518, 580, 498, 1640,
    518, 1662, 496, 5268, 4366, 4478, 496, 1662, 496, 582, 496, 1660,
    496, 1662, 494, 584, 494, 584, 494, 1664, 494, 584, 494, 586,
    494, 1664, 494, 584, 494, 584, 494, 1664, 492, 1664, 494, 586,
    492, 1666, 492, 586, 494, 586, 492, 1664, 494, 1664, 492, 1666,
    492, 1666, 492, 1664, 494, 1664, 494, 1664, 492, 1664, 494, 586,
    492, 586, 492, 586, 492, 586, 492, 586, 492, 586, 492, 1666,
    492, 1666, 492, 1666, 492, 586, 492, 586, 492, 1666, 492, 586,
    492, 586, 492, 586, 492, 586, 492, 586, 492, 1666, 492, 1666,
    492, 588, 492, 1666, 490, 1666, 494,
};
constexpr uint16_t IR_RAW_FAN_ON_LENGTH = sizeof(IR_RAW_FAN_ON_TIMINGS_US) / sizeof(IR_RAW_FAN_ON_TIMINGS_US[0]);
static_assert(IR_RAW_FAN_ON_LENGTH == 199, "Complete source FAN ON capture must contain 199 timings");
