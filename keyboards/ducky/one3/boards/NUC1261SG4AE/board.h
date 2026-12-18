// Copyright 2026 doombadroid (@doombadroid)
// SPDX-License-Identifier: GPL-2.0-or-later
// PQMK modified 2026-12-17: share the board definition across One 3 models.
// PQMK modified 2026-12-18: identify both NUC1261 flash variants.

#pragma once

/* Both NUC1261 parts use the NUC126SG4AE registers. PDID selects flash size. */
#define NUC126SG4AE
#define BOARD_NAME "Ducky One 3 (NUC1261)"

/* No HXT crystal on this board. */
#define NUC126_HSECLK 0U

#if !defined(_FROM_ASM_)
void boardInit(void);
#endif
