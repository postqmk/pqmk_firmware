// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>
void    pqp_init(void);
void    pqp_task(void);
void    pqp_receive(uint8_t *frame, uint8_t size);
bool    pqp_cancel(void); // true if session loss interrupted a handoff or observation
bool    pqp_transaction_active(void); // staging, waiting for the chord or allowing post-upload readback
bool    pqp_watching(void); // render the indicator, including its first frame
void    pqp_watch_flushed(void);
void    pqp_layout(uint8_t option);

typedef enum { PQP_LIGHT_PREVIEW, PQP_LIGHT_SAVE, PQP_LIGHT_REVERT } pqp_light_action_t;
void pqp_light_changed(uint8_t field, pqp_light_action_t action);

void     pqp_cancel_visible(void);
void     pqp_abort_upload(void);
uint8_t *superlumi_upload_buffer(void);
uint8_t  pqp_run(uint16_t size);
uint8_t  pqp_store(bool erase);
#ifdef PQP_DYNAMIC
void pqp_bind(uint8_t kind, uint8_t index, uint16_t a, uint16_t b, uint16_t c);
#endif
#ifdef PQP_EXTENDED_DIAGNOSTICS
void pqp_sample_edges(void);
void pqp_log(const char *text);
#endif
