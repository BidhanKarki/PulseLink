#ifndef UART_LINK_H
#define UART_LINK_H

#include <stdbool.h>
#include <stdint.h>

void uart_link_init(void);
void uart_link_send_status(bool finger, uint32_t bpm);
void uart_link_send_beat(uint32_t bpm);
bool uart_link_get_line(char *line, uint32_t size);

#endif
