#pragma once

void klog_open(void);
void klog_close(void);
void klog_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
