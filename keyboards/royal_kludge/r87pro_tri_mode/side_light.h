// Copyright 2024 SDK (@sdk66)
// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#define SIDE_LIGHT_FIRST_LED (RGB_MATRIX_LED_COUNT - SIDE_LIGHT_LED_COUNT)

// Copy the side light bar onto the RGB matrix; call from the indicator hook.
void side_light_render(void);
