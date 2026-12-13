#ifndef SQLUX_DIFFERENTIAL_TRACE_H
#define SQLUX_DIFFERENTIAL_TRACE_H

#include <stdint.h>

void sqlux_diff_trace_frame(uint64_t now, uint64_t frame_len);
void sqlux_diff_trace_present(void);

#endif
