// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// Host stand-in for quantum/eeconfig.h: the part superlumi.c uses

#pragma once

#include "rgb_matrix.h"

void eeconfig_read_rgb_matrix(rgb_config_t *config);
