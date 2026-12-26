
#include "uart_link.h"

#include <stdio.h>
#include <stdint.h>
#include "cybsp.h"
#include "xmc_uart.h"

#define LINK_UART XMC_UART0_CH1
#define RX_SIZE 128

static volatile uint8_t rx_buffer[RX_SIZE];
static volatile uint8_t rx_head = 0;
static volatile uint8_t rx_tail = 0;


void USIC0_1_IRQHandler(void)
{
    uint32_t flags = XMC_UART_CH_GetStatusFlag(LINK_UART);

    if (flags & XMC_UART_CH_STATUS_FLAG_RECEIVE_INDICATION)
    {
        uint8_t c = (uint8_t)XMC_UART_CH_GetReceivedData(LINK_UART);

        XMC_UART_CH_ClearStatusFlag(
            LINK_UART,
            XMC_UART_CH_STATUS_FLAG_RECEIVE_INDICATION
        );

        uint8_t next = (rx_head + 1) % RX_SIZE;

        if (next != rx_tail)
        {
            rx_buffer[rx_head] = c;
            rx_head = next;
        }
    }
}



void uart_link_init(void)
{
    // uart pins and baud rate are configured by cybsp_init

    XMC_UART_CH_SelectInterruptNodePointer(
        LINK_UART,
        XMC_UART_CH_INTERRUPT_NODE_POINTER_RECEIVE,
        1
    );

    // clear any old receive flag
    XMC_UART_CH_ClearStatusFlag(
        LINK_UART,
        XMC_UART_CH_STATUS_FLAG_RECEIVE_INDICATION
    );

    // enable standard receive interrupt
    XMC_UART_CH_EnableEvent(
        LINK_UART,
        XMC_UART_CH_EVENT_STANDARD_RECEIVE
    );

    NVIC_ClearPendingIRQ(USIC0_1_IRQn);
    NVIC_SetPriority(USIC0_1_IRQn, 62);
    NVIC_EnableIRQ(USIC0_1_IRQn);

    XMC_UART_CH_Start(LINK_UART);
}


static void send_text(const char *text)
{
    while (*text)
    {
        XMC_UART_CH_Transmit(LINK_UART, (uint8_t)*text);
        text++;
    }
}

void uart_link_send_status(bool finger, uint32_t bpm)
{
    char message[32];

    snprintf(message, sizeof(message),
             "S,%u,%lu\n",
             finger ? 1 : 0,
             (unsigned long)bpm);

    send_text(message);
}

void uart_link_send_beat(uint32_t bpm)
{
    char message[32];

    snprintf(message, sizeof(message),
             "B,%lu\n", (unsigned long)bpm);

    send_text(message);
}

bool uart_link_get_line(char *line, uint32_t size)
{
    static char partial[32];
    static uint32_t length = 0;

    while (rx_tail != rx_head)
    {
        char c = (char)rx_buffer[rx_tail];
        rx_tail = (rx_tail + 1) % RX_SIZE;

        if (c == '\n')
        {
            if (length > 0)
            {
                partial[length] = '\0';

                snprintf(line, size, "%s", partial);
                length = 0;
                return true;
            }

            length = 0;
        }
        else if (length < sizeof(partial) - 1)
        {
            partial[length++] = c;
        }
        else
        {
            length = 0;
        }
    }

    return false;
}
