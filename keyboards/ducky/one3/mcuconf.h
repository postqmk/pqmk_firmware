// Copyright 2026 doombadroid (@doombadroid)
// SPDX-License-Identifier: GPL-2.0-or-later
// PQMK modified 2026-12-17: give USB priority over the system tick.
// PQMK modified 2026-12-18: enable atomic GPIO pin writes.

#pragma once

#define NUC126_MCUCONF

/* Crystal-less board (PF3/PF4 are LED GPIO): HCLK + USB from HIRC48, trimmed to USB SOF at runtime. */
#define NUC126_HSI_ENABLED TRUE
#define NUC126_HSI48_ENABLED TRUE
#define NUC126_HSE_ENABLED FALSE
#define NUC126_LSE_ENABLED FALSE
#define NUC126_PLL_ENABLED FALSE

/* Keep CONFIG out of the image. Only the guarded One 3 migration may update it. */
#define NUC126_CONFIG_ENABLED FALSE

#define NUC126_USB_USE_USB1 TRUE
#define NUC126_USB_IRQ_PRIORITY 2
#define NUC126_ST_IRQ_PRIORITY 3
#define NUC126_PAL_USE_PIN_DATA TRUE
