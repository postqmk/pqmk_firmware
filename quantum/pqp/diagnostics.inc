// SPDX-License-Identifier: GPL-2.0-or-later
// Sample only during visible observation. Count raw transitions within the
// debounce interval, saturating at 255. No input history survives a session.
extern matrix_row_t raw_matrix[MATRIX_ROWS];
static matrix_row_t previous[MATRIX_ROWS];
static uint16_t     last_edge[MATRIX_ROWS][MATRIX_COLS];
static uint8_t      bounce[MATRIX_ROWS][MATRIX_COLS];
static void         begin_observation(void) {
    memcpy(previous, raw_matrix, sizeof(previous));
    memset(bounce, 0, sizeof(bounce));
    memset(last_edge, 0, sizeof(last_edge));
}
void pqp_sample_edges(void) {
    if (watch_state() != WATCH_VISIBLE) return;
    // A watch lasts ten seconds. Count from one within this session so
    // zero always means no previous edge, even when the timer wraps.
    uint16_t now = timer_elapsed32(watch_since) + 1;
    for (uint8_t r = 0; r < MATRIX_ROWS; r++) {
        matrix_row_t diff = previous[r] ^ raw_matrix[r];
        previous[r]       = raw_matrix[r];
        for (uint8_t c = 0; diff; c++, diff >>= 1) {
            if (!(diff & 1)) continue;
            if (last_edge[r][c] && TIMER_DIFF_16(now, last_edge[r][c]) <= DEBOUNCE && bounce[r][c] < 255) bounce[r][c]++;
            last_edge[r][c] = now;
        }
    }
}
