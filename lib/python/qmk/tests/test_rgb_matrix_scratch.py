"""The RK87's RGB Matrix scratch budget, checked without a cross-compiler."""
import subprocess

import pytest


@pytest.mark.parametrize(
    'effects,size', [
        ('', 0),
        ('PIXEL_FRACTAL', 51),
        ('STARLIGHT_SMOOTH', 87),
        ('DIGITAL_RAIN', 102),
        ('TYPING_HEATMAP', 102),
        ('DIGITAL_RAIN TYPING_HEATMAP STARLIGHT_SMOOTH PIXEL_FRACTAL', 102),
        ('PIXEL_FLOW', 261),
        ('PIXEL_FLOW DIGITAL_RAIN TYPING_HEATMAP STARLIGHT_SMOOTH PIXEL_FRACTAL', 261),
    ]
)
def test_effect_scratch(effects, size):
    check_scratch(''.join(f'#define ENABLE_RGB_MATRIX_{effect}\n' for effect in effects.split()), size)


def test_custom_scratch():
    types = """
#define RGB_MATRIX_KB_SCRATCH struct { uint8_t keys[87]; }
#define RGB_MATRIX_USER_SCRATCH union { uint8_t phase[150]; rgb_t trail[40]; }
"""
    check_scratch(types, 0)
    check_scratch(types + '#define RGB_MATRIX_CUSTOM_KB\n', 87)
    check_scratch(
        types + """
#define RGB_MATRIX_CUSTOM_KB
#define RGB_MATRIX_CUSTOM_USER
#define ENABLE_RGB_MATRIX_TYPING_HEATMAP
""", 150, """
void render(void) {
    g_rgb_matrix_scratch.kb.keys[0] = 1;
    g_rgb_matrix_scratch.user.trail[0].r = 2;
}
"""
    )


def check_scratch(defines, size, extra=''):
    source = f"""
#define MATRIX_ROWS 17
#define MATRIX_COLS 6
#define RGB_MATRIX_LED_COUNT 87
{defines}
#include "post_config.h"
#include "rgb_matrix_scratch.h"
#ifdef RGB_MATRIX_EFFECT_SCRATCH
_Static_assert(sizeof(g_rgb_matrix_scratch) == {size}, "wrong scratch size");
#elif {size}
#    error missing scratch
#endif
#ifdef RGB_MATRIX_FRAMEBUFFER_EFFECTS
_Static_assert(sizeof(g_rgb_frame_buffer) == 102, "lost framebuffer array type");
#endif
{extra}
"""
    subprocess.run(['cc', '-std=gnu11', '-Iquantum/rgb_matrix', '-Iquantum', '-Iplatforms', '-x', 'c', '-fsyntax-only', '-'], input=source, text=True, check=True)
