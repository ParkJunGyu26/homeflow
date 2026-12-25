#pragma once
#include <stdint.h>

// Original remote OFF confirmed by user; capture_sequence=2, 2026-10-08.
// Source: analytics/results/original-remote-off-20261008-0107/captures.jsonl
// Microseconds from resultToSourceCode, not receiver rawbuf ticks.
// Contains two complete frames and their 5220 us gap. No added repeat.
// uint16 little-endian SHA-256: 988d4268aa23e097d3ce61862a132777a1e6c4ab6c516be6fb003dc15b8074e0
constexpr uint16_t IR_RAW_OFF_TIMINGS_US[] = {
    4424, 4416, 558, 1600, 560, 518, 562, 1596, 560, 1596, 562, 516,
    560, 518, 562, 1598, 562, 516, 560, 518, 562, 1596, 560, 518,
    562, 516, 562, 1598, 560, 1598, 560, 518, 562, 1596, 562, 516,
    562, 1596, 560, 1598, 560, 1598, 560, 1598, 560, 518, 562, 1596,
    562, 1598, 562, 1596, 558, 518, 558, 520, 584, 494, 560, 518,
    560, 1600, 558, 520, 560, 520, 558, 1602, 552, 1608, 550, 1606,
    550, 526, 556, 526, 552, 526, 552, 526, 552, 526, 552, 528,
    550, 530, 548, 530, 548, 1636, 520, 1638, 518, 1638, 522, 1636,
    518, 1640, 518, 5220, 4444, 4400, 574, 1586, 572, 532, 546, 1586,
    574, 1582, 574, 532, 544, 534, 520, 1610, 574, 532, 518, 560,
    520, 1612, 548, 532, 542, 536, 538, 1618, 544, 1614, 544, 534,
    518, 1638, 520, 558, 520, 1638, 520, 1638, 520, 1638, 520, 1638,
    522, 556, 520, 1638, 520, 1638, 520, 1638, 520, 558, 520, 560,
    520, 556, 520, 558, 522, 1638, 520, 558, 522, 558, 520, 1638,
    520, 1638, 520, 1640, 520, 558, 520, 558, 520, 558, 520, 560,
    520, 560, 520, 560, 518, 580, 498, 580, 498, 1660, 498, 1660,
    498, 1660, 498, 1660, 498, 1660, 498,
};
constexpr uint16_t IR_RAW_OFF_LENGTH = sizeof(IR_RAW_OFF_TIMINGS_US) / sizeof(IR_RAW_OFF_TIMINGS_US[0]);
static_assert(IR_RAW_OFF_LENGTH == 199, "Original OFF capture must contain 199 timings");
