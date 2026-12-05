/*
 * QEMU 16550A UART emulation
 *
 * Copyright (c) 2003-2004 Fabrice Bellard
 * Copyright (c) 2008 Citrix Systems, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "hw/char/serial.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "chardev/char-serial.h"
#include "qapi/error.h"
#include "qemu/timer.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "qemu/error-report.h"
#include "trace.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/qdev-clock.h"

#define UART_LCR_DLAB   0x80    /* Divisor latch access bit */
#define UART_LCR_SB     0x40    /* Set break */
#define UART_LCR_EPS    0x10    /* Even parity select */
#define UART_LCR_PEN    0x08    /* Parity enable */
#define UART_LCR_NSTB   0x04    /* Number of stop bits */
#define UART_LCR_WLS    0x03    /* Word length select */

#define UART_IER_MSI    0x08    /* Enable Modem status interrupt */
#define UART_IER_RLSI   0x04    /* Enable receiver line status interrupt */
#define UART_IER_THRI   0x02    /* Enable Transmitter holding register int. */
#define UART_IER_RDI    0x01    /* Enable receiver data interrupt */

#define UART_IIR_NO_INT 0x01    /* No interrupts pending */
#define UART_IIR_ID     0x06    /* Mask for the interrupt ID */

#define UART_IIR_MSI    0x00    /* Modem status interrupt */
#define UART_IIR_THRI   0x02    /* Transmitter holding register empty */
#define UART_IIR_RDI    0x04    /* Receiver data interrupt */
#define UART_IIR_RLSI   0x06    /* Receiver line status interrupt */
#define UART_IIR_CTI    0x0C    /* Character Timeout Indication */

#define UART_IIR_FENF   0x80    /* Fifo enabled, but not functioning */
#define UART_IIR_FE     0xC0    /* Fifo enabled */

/*
 * These are the definitions for the Modem Control Register
 */
#define UART_MCR_LOOP   0x10    /* Enable loopback test mode */
#define UART_MCR_OUT2   0x08    /* Out2 complement */
#define UART_MCR_OUT1   0x04    /* Out1 complement */
#define UART_MCR_RTS    0x02    /* RTS complement */
#define UART_MCR_DTR    0x01    /* DTR complement */

/*
 * These are the definitions for the Modem Status Register
 */
#define UART_MSR_DCD        0x80    /* Data Carrier Detect */
#define UART_MSR_RI         0x40    /* Ring Indicator */
#define UART_MSR_DSR        0x20    /* Data Set Ready */
#define UART_MSR_CTS        0x10    /* Clear to Send */
#define UART_MSR_DDCD       0x08    /* Delta DCD */
#define UART_MSR_TERI       0x04    /* Trailing edge ring indicator */
#define UART_MSR_DDSR       0x02    /* Delta DSR */
#define UART_MSR_DCTS       0x01    /* Delta CTS */
#define UART_MSR_ANY_DELTA  0x0F    /* Any of the delta bits! */

#define UART_LSR_TEMT       0x40    /* Transmitter empty */
#define UART_LSR_THRE       0x20    /* Transmit-hold-register empty */
#define UART_LSR_BI         0x10    /* Break interrupt indicator */
#define UART_LSR_FE         0x08    /* Frame error indicator */
#define UART_LSR_PE         0x04    /* Parity error indicator */
#define UART_LSR_OE         0x02    /* Overrun error indicator */
#define UART_LSR_DR         0x01    /* Receiver data ready */
#define UART_LSR_INT_ANY    0x1E    /* Any of the lsr-interrupt-triggering status bits */

/* Interrupt trigger levels. The byte-counts are for 16550A - in newer UARTs the byte-count for each ITL is higher. */

#define UART_FCR_ITL_1      0x00 /* 1 byte ITL */
#define UART_FCR_ITL_2      0x40 /* 4 bytes ITL */
#define UART_FCR_ITL_3      0x80 /* 8 bytes ITL */
#define UART_FCR_ITL_4      0xC0 /* 14 bytes ITL */

#define UART_FCR_DMS        0x08    /* DMA Mode Select */
#define UART_FCR_XFR        0x04    /* XMIT Fifo Reset */
#define UART_FCR_RFR        0x02    /* RCVR Fifo Reset */
#define UART_FCR_FE         0x01    /* FIFO Enable */

#define MAX_XMIT_RETRY      4

static void serial_receive1(void *opaque, const uint8_t *buf, int size);
static void serial_xmit(SerialState *s);
static void serial_update_irq(SerialState *s);
static gboolean serial_watch_cb(void *do_not_use, GIOCondition cond,
                                void *opaque);

static void serial_tx_line_set(SerialState *s, int level)
{
    s->tx_line_level = !!level;
    qemu_set_irq(s->tx_line, level);
}

static void serial_tx_line_end(void *opaque)
{
    SerialState *s = opaque;

    serial_tx_line_set(s, 1);
}

static void serial_tx_line_pulse(SerialState *s)
{
    int64_t now;

    if (!s->wire_lines) {
        return;
    }
    if (s->mcr & UART_MCR_LOOP) {
        serial_tx_line_set(s, 1);
        return;
    }

    now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    serial_tx_line_set(s, 0);
    timer_mod(s->tx_line_timer,
              now + MAX(s->char_transmit_time, INT64_C(1)));
}

static void serial_rx_line_set(void *opaque, int n, int level)
{
    SerialState *s = opaque;

    if (!s->wire_lines || n != 0 || level < 0) {
        return;
    }

    s->rx_line_level = !!level;
}

static inline void recv_fifo_put(SerialState *s, uint8_t chr)
{
    /* Receive overruns do not overwrite FIFO contents. */
    if (!fifo8_is_full(&s->recv_fifo)) {
        fifo8_push(&s->recv_fifo, chr);
    } else {
        s->lsr |= UART_LSR_OE;
    }
}

static void serial_update_irq(SerialState *s)
{
    uint8_t tmp_iir = UART_IIR_NO_INT;

    if ((s->ier & UART_IER_RLSI) && (s->lsr & UART_LSR_INT_ANY)) {
        tmp_iir = UART_IIR_RLSI;
    } else if ((s->ier & UART_IER_RDI) && s->timeout_ipending) {
        /* Note that(s->ier & UART_IER_RDI) can mask this interrupt,
         * this is not in the specification but is observed on existing
         * hardware.  */
        tmp_iir = UART_IIR_CTI;
    } else if ((s->ier & UART_IER_RDI) && (s->lsr & UART_LSR_DR) &&
               (!(s->fcr & UART_FCR_FE) ||
                fifo8_num_used(&s->recv_fifo) >= s->recv_fifo_itl)) {
        tmp_iir = UART_IIR_RDI;
    } else if ((s->ier & UART_IER_THRI) && s->thr_ipending) {
        tmp_iir = UART_IIR_THRI;
    } else if ((s->ier & UART_IER_MSI) && (s->msr & UART_MSR_ANY_DELTA)) {
        tmp_iir = UART_IIR_MSI;
    }

    s->iir = tmp_iir | (s->iir & 0xF0);

    if (tmp_iir != UART_IIR_NO_INT) {
        qemu_irq_raise(s->irq);
    } else {
        qemu_irq_lower(s->irq);
    }
}

static void serial_update_parameters(SerialState *s)
{
    float speed;
    int parity, data_bits, stop_bits, frame_size;
    QEMUSerialSetParams ssp;

    /* Start bit. */
    frame_size = 1;
    if (s->lcr & UART_LCR_PEN) {
        /* Parity bit. */
        frame_size++;
        if (s->lcr & UART_LCR_EPS)
            parity = 'E';
        else
            parity = 'O';
    } else {
            parity = 'N';
    }
    if (s->lcr & UART_LCR_NSTB) {
        stop_bits = 2;
    } else {
        stop_bits = 1;
    }

    data_bits = (s->lcr & UART_LCR_WLS) + 5;
    frame_size += data_bits + stop_bits;
    if (clock_has_source(s->uartclk)) {
        s->baudbase = clock_get_hz(s->uartclk) / 16;
        s->frame_ticks = 16ULL * s->divider * frame_size;
        if (!s->baudbase || !s->divider) {
            s->char_transmit_time = 0;
            return;
        }
    }
    /* Zero divisor should give about 3500 baud */
    speed = (s->divider == 0) ? 3500 : (float) s->baudbase / s->divider;
    ssp.speed = speed;
    ssp.parity = parity;
    ssp.data_bits = data_bits;
    ssp.stop_bits = stop_bits;
    s->char_transmit_time =  (NANOSECONDS_PER_SECOND / speed) * frame_size;
    if (clock_has_source(s->uartclk)) {
        s->char_transmit_time =
            clock_ticks_to_ns(s->uartclk, s->frame_ticks) + 1;
    }
    qemu_chr_fe_ioctl(&s->chr, CHR_IOCTL_SERIAL_SET_PARAMS, &ssp);
    trace_serial_update_parameters(speed, parity, data_bits, stop_bits);
}

static unsigned serial_tx_queued(SerialState *s)
{
    return (s->fcr & UART_FCR_FE) ? fifo8_num_used(&s->xmit_fifo) :
                                   !(s->lsr & UART_LSR_THRE);
}

static void serial_tx_load(SerialState *s)
{
    if (s->fcr & UART_FCR_FE) {
        s->tsr = fifo8_pop(&s->xmit_fifo);
        if (fifo8_is_empty(&s->xmit_fifo)) {
            s->lsr |= UART_LSR_THRE;
        }
    } else {
        s->tsr = s->thr;
        s->lsr |= UART_LSR_THRE;
    }
    s->tx_busy = true;
}

/*
 * Complete the pending transfer when the functional clock is gated.
 *
 * In hardware the shifter stalls until the clock returns, but software that
 * polls LSR for THRE|TEMT in order to reprogram that very clock (the early
 * console being the common case) would then never make progress and hang the
 * machine.  Report the transmitter as idle again and hand the queued bytes to
 * the backend, keeping the clock-driven pacing for the enabled case.
 */
static void serial_tx_flush_gated(SerialState *s)
{
    uint8_t byte;
    int sent;

    while (s->tx_busy || serial_tx_queued(s)) {
        if (!s->tx_busy) {
            serial_tx_load(s);
            if (s->lsr & UART_LSR_THRE) {
                s->thr_ipending = 1;
            }
        }
        byte = s->tsr;
        sent = (s->mcr & UART_MCR_LOOP) ? 1 :
               qemu_chr_fe_write(&s->chr, &byte, 1);
        if (sent != 1) {
            if (sent < 0 && errno == EAGAIN) {
                s->watch_tag = qemu_chr_fe_add_watch(
                    &s->chr, G_IO_OUT | G_IO_HUP, serial_watch_cb, s);
                return;
            }
            /* Drop the byte rather than wedge the transmitter. */
        }
        if (sent > 0) {
            serial_tx_line_pulse(s);
        }
        if (s->mcr & UART_MCR_LOOP) {
            serial_receive1(s, &byte, 1);
        }
        s->tx_busy = false;
        s->tx_ticks = 0;
        s->tx_subns = 0;
    }
    if (!s->tx_busy) {
        s->lsr |= UART_LSR_THRE | UART_LSR_TEMT;
    }
}

static bool serial_clock_gated(SerialState *s)
{
    return clock_has_source(s->uartclk) && !clock_is_enabled(s->uartclk);
}

static void serial_rx_timeout_restart(SerialState *s, uint64_t now)
{
    s->rx_timeout_ticks = 0;
    if (serial_clock_gated(s)) {
        s->rx_timeout_ticks = 4 * s->frame_ticks;
        timer_del(s->fifo_timeout_timer);
    } else {
        timer_mod(s->fifo_timeout_timer, now + 4 * s->char_transmit_time);
    }
}

/* Complete elapsed frames in one backend write, at FIFO/IRQ boundaries. */
void serial_update_tx(SerialState *s)
{
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint8_t bytes[257];
    bool was_empty;
    unsigned count, queued;
    int sent;

    if (!clock_has_source(s->uartclk) || !s->xmit_timer) {
        return;
    }
    timer_del(s->xmit_timer);
    if (!clock_is_enabled(s->uartclk)) {
        s->tx_last_ns = now;
        serial_tx_flush_gated(s);
        serial_update_irq(s);
        return;
    }
    /* Clock is running: pace the transfer from the clock ticks. */
    {
        uint64_t period = clock_get(s->uartclk);
        uint64_t low, high;

        if (s->tx_period && s->tx_period != period) {
            mulu64(&low, &high, s->tx_subns, period);
            divu128(&low, &high, s->tx_period);
            s->tx_subns = low;
        }
        s->tx_period = period;
        if (s->tx_busy && !s->watch_tag && now > s->tx_last_ns) {
            uint64_t elapsed = now - s->tx_last_ns;

            low = (elapsed << 32) + s->tx_subns;
            high = (elapsed >> 32) + (low < s->tx_subns);
            s->tx_subns = divu128(&low, &high, period);
            s->tx_ticks += low;
        }
    }
    s->tx_last_ns = now;
    was_empty = s->lsr & UART_LSR_THRE;
    if (!s->tx_busy && serial_tx_queued(s)) {
        serial_tx_load(s);
        s->tx_ticks = 0;
        s->tx_subns = 0;
    }
    if (!s->tx_busy || !s->frame_ticks || !clock_is_enabled(s->uartclk)) {
        goto status;
    }
    queued = serial_tx_queued(s);
    count = MIN(s->tx_ticks / s->frame_ticks, queued + 1);
    if (!count || s->watch_tag) {
        goto schedule;
    }
    bytes[0] = s->tsr;
    if (count > 1) {
        if (s->fcr & UART_FCR_FE) {
            fifo8_peek_buf(&s->xmit_fifo, bytes + 1, count - 1);
        } else {
            bytes[1] = s->thr;
        }
    }
    if ((s->mcr & UART_MCR_LOOP) ||
        !qemu_chr_fe_backend_connected(&s->chr)) {
        sent = count;
    } else {
        sent = qemu_chr_fe_write(&s->chr, bytes, count);
    }
    if (sent < 0 && errno != EAGAIN) {
        sent = count;
    }
    if (sent > 0) {
        serial_tx_line_pulse(s);
        s->tx_ticks -= s->frame_ticks * sent;
        s->last_xmit_ts = now - clock_ticks_to_ns(s->uartclk, s->tx_ticks);
        if (sent > 1 && (s->fcr & UART_FCR_FE)) {
            fifo8_drop(&s->xmit_fifo, sent - 1);
        } else if (sent > 1) {
            s->lsr |= UART_LSR_THRE;
        }
        if (s->mcr & UART_MCR_LOOP) {
            serial_receive1(s, bytes, sent);
            serial_rx_timeout_restart(s, s->last_xmit_ts);
        }
        s->tx_busy = false;
        if (serial_tx_queued(s)) {
            serial_tx_load(s);
        } else {
            s->tx_ticks = 0;
            s->tx_subns = 0;
        }
    }
    if (sent < (int)count) {
        /* A full host transport holds the current shift register. */
        s->tx_ticks = MIN(s->tx_ticks, s->frame_ticks);
        s->tx_subns = 0;
        s->watch_tag = qemu_chr_fe_add_watch(&s->chr, G_IO_OUT | G_IO_HUP,
                                            serial_watch_cb, s);
    }
schedule:
    if (s->tx_busy && !s->watch_tag && clock_is_enabled(s->uartclk)) {
        uint64_t ticks = s->frame_ticks * MAX(1, serial_tx_queued(s));

        ticks -= MIN(ticks, s->tx_ticks);
        uint64_t delay = clock_ticks_to_ns(s->uartclk, ticks);

        delay -= MIN(delay, s->tx_subns >> 32);
        timer_mod(s->xmit_timer, now + delay + 1);
    }
status:
    if (!serial_tx_queued(s)) {
        s->lsr |= UART_LSR_THRE;
        if (!was_empty) {
            s->thr_ipending = 1;
        }
    }
    if (!s->tx_busy && (s->lsr & UART_LSR_THRE)) {
        s->lsr |= UART_LSR_TEMT;
    }
    serial_update_irq(s);
}

static void serial_xmit_timer(void *opaque)
{
    serial_update_tx(opaque);
}

static void fifo_timeout_int(void *opaque);

static void serial_clock_update(void *opaque, ClockEvent event)
{
    SerialState *s = opaque;
    uint64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!s->xmit_timer) {
        return;
    }
    if (event == ClockPreUpdate) {
        serial_update_tx(s);
        if (timer_pending(s->fifo_timeout_timer)) {
            int64_t remaining =
                timer_expire_time_ns(s->fifo_timeout_timer) - now;

            timer_del(s->fifo_timeout_timer);
            if (remaining <= 0) {
                fifo_timeout_int(s);
            } else {
                s->rx_timeout_ticks =
                    MAX(1, clock_ns_to_ticks(s->uartclk, remaining));
            }
        }
        return;
    }
    serial_update_parameters(s);
    if (clock_is_enabled(s->uartclk) && s->rx_timeout_ticks) {
        timer_mod(s->fifo_timeout_timer, now +
                  clock_ticks_to_ns(s->uartclk, s->rx_timeout_ticks) + 1);
        s->rx_timeout_ticks = 0;
    }
    serial_update_tx(s);
    qemu_chr_fe_accept_input(&s->chr);
}

static void serial_update_msl(SerialState *s)
{
    uint8_t omsr;
    int flags;

    timer_del(s->modem_status_poll);

    if (qemu_chr_fe_ioctl(&s->chr, CHR_IOCTL_SERIAL_GET_TIOCM,
                          &flags) == -ENOTSUP) {
        s->poll_msl = -1;
        return;
    }

    omsr = s->msr;

    s->msr = (flags & CHR_TIOCM_CTS) ? s->msr | UART_MSR_CTS : s->msr & ~UART_MSR_CTS;
    s->msr = (flags & CHR_TIOCM_DSR) ? s->msr | UART_MSR_DSR : s->msr & ~UART_MSR_DSR;
    s->msr = (flags & CHR_TIOCM_CAR) ? s->msr | UART_MSR_DCD : s->msr & ~UART_MSR_DCD;
    s->msr = (flags & CHR_TIOCM_RI) ? s->msr | UART_MSR_RI : s->msr & ~UART_MSR_RI;

    if (s->msr != omsr) {
         /* Set delta bits */
         s->msr = s->msr | ((s->msr >> 4) ^ (omsr >> 4));
         /* UART_MSR_TERI only if change was from 1 -> 0 */
         if ((s->msr & UART_MSR_TERI) && !(omsr & UART_MSR_RI))
             s->msr &= ~UART_MSR_TERI;
         serial_update_irq(s);
    }

    /* The real 16550A apparently has a 250ns response latency to line status changes.
       We'll be lazy and poll only every 10ms, and only poll it at all if MSI interrupts are turned on */

    if (s->poll_msl) {
        timer_mod(s->modem_status_poll, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  NANOSECONDS_PER_SECOND / 100);
    }
}

static gboolean serial_watch_cb(void *do_not_use, GIOCondition cond,
                                void *opaque)
{
    SerialState *s = opaque;
    if (clock_has_source(s->uartclk)) {
        s->tx_last_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    s->watch_tag = 0;
    serial_xmit(s);
    return G_SOURCE_REMOVE;
}

static void serial_xmit(SerialState *s)
{
    if (clock_has_source(s->uartclk)) {
        serial_update_tx(s);
        return;
    }
    do {
        assert(!(s->lsr & UART_LSR_TEMT));
        if (s->tsr_retry == 0) {
            assert(!(s->lsr & UART_LSR_THRE));

            if (s->fcr & UART_FCR_FE) {
                assert(!fifo8_is_empty(&s->xmit_fifo));
                s->tsr = fifo8_pop(&s->xmit_fifo);
                if (fifo8_is_empty(&s->xmit_fifo)) {
                    s->lsr |= UART_LSR_THRE;
                }
            } else {
                s->tsr = s->thr;
                s->lsr |= UART_LSR_THRE;
            }
            if ((s->lsr & UART_LSR_THRE) && !s->thr_ipending) {
                s->thr_ipending = 1;
                serial_update_irq(s);
            }
        }

        if (s->mcr & UART_MCR_LOOP) {
            /* in loopback mode, say that we just received a char */
            serial_receive1(s, &s->tsr, 1);
        } else {
            int rc = qemu_chr_fe_write(&s->chr, &s->tsr, 1);

            if ((rc == 0 ||
                 (rc == -1 && errno == EAGAIN)) &&
                s->tsr_retry < MAX_XMIT_RETRY) {
                assert(s->watch_tag == 0);
                s->watch_tag =
                    qemu_chr_fe_add_watch(&s->chr, G_IO_OUT | G_IO_HUP,
                                          serial_watch_cb, s);
                if (s->watch_tag > 0) {
                    s->tsr_retry++;
                    return;
                }
            }
        }
        serial_tx_line_pulse(s);
        s->tsr_retry = 0;

        /* Transmit another byte if it is already available. It is only
           possible when FIFO is enabled and not empty. */
    } while (!(s->lsr & UART_LSR_THRE));

    s->last_xmit_ts = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->lsr |= UART_LSR_TEMT;
}

static void serial_write_fcr(SerialState *s, uint8_t val)
{
    /* Set fcr - val only has the bits that are supposed to "stick" */
    s->fcr = val;

    if (val & UART_FCR_FE) {
        s->iir |= UART_IIR_FE;
        /* Set recv_fifo trigger Level */
        switch (val & 0xC0) {
        case UART_FCR_ITL_1:
            s->recv_fifo_itl = 1;
            break;
        case UART_FCR_ITL_2:
            s->recv_fifo_itl = s->fifo_size / 4;
            break;
        case UART_FCR_ITL_3:
            s->recv_fifo_itl = s->fifo_size / 2;
            break;
        case UART_FCR_ITL_4:
            s->recv_fifo_itl = s->fifo_size - 2;
            break;
        }
    } else {
        s->iir &= ~UART_IIR_FE;
    }
}

static void serial_update_tiocm(SerialState *s)
{
    int flags;

    qemu_chr_fe_ioctl(&s->chr, CHR_IOCTL_SERIAL_GET_TIOCM, &flags);

    flags &= ~(CHR_TIOCM_RTS | CHR_TIOCM_DTR);

    if (s->mcr & UART_MCR_RTS) {
        flags |= CHR_TIOCM_RTS;
    }
    if (s->mcr & UART_MCR_DTR) {
        flags |= CHR_TIOCM_DTR;
    }

    qemu_chr_fe_ioctl(&s->chr, CHR_IOCTL_SERIAL_SET_TIOCM, &flags);
}

static void serial_ioport_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    SerialState *s = opaque;

    assert(size == 1 && addr < 8);
    if (s->reset_asserted) {
        return;
    }
    serial_update_tx(s);
    trace_serial_write(addr, val);
    switch(addr) {
    default:
    case 0:
        if (s->lcr & UART_LCR_DLAB) {
            s->divider = deposit32(s->divider, 8 * addr, 8, val);
            serial_update_parameters(s);
        } else {
            if (s->block_io_when_gated && serial_clock_gated(s)) {
                break;
            }
            s->thr = (uint8_t) val;
            if(s->fcr & UART_FCR_FE) {
                /* xmit overruns overwrite data, so make space if needed */
                if (fifo8_is_full(&s->xmit_fifo)) {
                    fifo8_pop(&s->xmit_fifo);
                }
                fifo8_push(&s->xmit_fifo, s->thr);
            }
            s->thr_ipending = 0;
            s->lsr &= ~UART_LSR_THRE;
            s->lsr &= ~UART_LSR_TEMT;
            serial_update_irq(s);
            if (s->tsr_retry == 0) {
                serial_xmit(s);
            }
        }
        break;
    case 1:
        if (s->lcr & UART_LCR_DLAB) {
            s->divider = deposit32(s->divider, 8 * addr, 8, val);
            serial_update_parameters(s);
        } else {
            uint8_t changed = (s->ier ^ val) & 0x0f;
            s->ier = val & 0x0f;
            /* If the backend device is a real serial port, turn polling of the modem
             * status lines on physical port on or off depending on UART_IER_MSI state.
             */
            if ((changed & UART_IER_MSI) && s->poll_msl >= 0) {
                if (s->ier & UART_IER_MSI) {
                     s->poll_msl = 1;
                     serial_update_msl(s);
                } else {
                     timer_del(s->modem_status_poll);
                     s->poll_msl = 0;
                }
            }

            /* Turning on the THRE interrupt on IER can trigger the interrupt
             * if LSR.THRE=1, even if it had been masked before by reading IIR.
             * This is not in the datasheet, but Windows relies on it.  It is
             * unclear if THRE has to be resampled every time THRI becomes
             * 1, or only on the rising edge.  Bochs does the latter, and Windows
             * always toggles IER to all zeroes and back to all ones, so do the
             * same.
             *
             * If IER.THRI is zero, thr_ipending is not used.  Set it to zero
             * so that the thr_ipending subsection is not migrated.
             */
            if (changed & UART_IER_THRI) {
                if ((s->ier & UART_IER_THRI) && (s->lsr & UART_LSR_THRE)) {
                    s->thr_ipending = 1;
                } else {
                    s->thr_ipending = 0;
                }
            }

            if (changed) {
                serial_update_irq(s);
            }
        }
        break;
    case 2:
        /* Did the enable/disable flag change? If so, make sure FIFOs get flushed */
        if ((val ^ s->fcr) & UART_FCR_FE) {
            val |= UART_FCR_XFR | UART_FCR_RFR;
        }

        /* FIFO clear */

        if (val & UART_FCR_RFR) {
            s->lsr &= ~(UART_LSR_DR | UART_LSR_BI);
            timer_del(s->fifo_timeout_timer);
            s->timeout_ipending = 0;
            fifo8_reset(&s->recv_fifo);
        }

        if (val & UART_FCR_XFR) {
            s->lsr |= UART_LSR_THRE;
            s->thr_ipending = 1;
            fifo8_reset(&s->xmit_fifo);
        }

        serial_write_fcr(s, val & 0xC9);
        serial_update_irq(s);
        break;
    case 3:
        {
            int break_enable;
            s->lcr = val;
            serial_update_parameters(s);
            break_enable = !!(val & UART_LCR_SB);
            if (break_enable != s->last_break_enable) {
                s->last_break_enable = break_enable;
                qemu_chr_fe_ioctl(&s->chr, CHR_IOCTL_SERIAL_SET_BREAK,
                                  &break_enable);
            }
        }
        break;
    case 4:
        {
            int old_mcr = s->mcr;
            s->mcr = val & 0x1f;
            if ((s->mcr & UART_MCR_LOOP) &&
                !(old_mcr & UART_MCR_LOOP)) {
                timer_del(s->tx_line_timer);
                serial_tx_line_set(s, 1);
            }
            if (val & UART_MCR_LOOP)
                break;

            if (s->poll_msl >= 0 && old_mcr != s->mcr) {
                serial_update_tiocm(s);
                /* Update the modem status after a one-character-send wait-time, since there may be a response
                   from the device/computer at the other end of the serial line */
                timer_mod(s->modem_status_poll, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->char_transmit_time);
            }
        }
        break;
    case 5:
        break;
    case 6:
        break;
    case 7:
        s->scr = val;
        break;
    }
}

static uint64_t serial_ioport_read(void *opaque, hwaddr addr, unsigned size)
{
    SerialState *s = opaque;
    uint32_t ret;

    assert(size == 1 && addr < 8);
    serial_update_tx(s);
    switch(addr) {
    default:
    case 0:
        if (s->lcr & UART_LCR_DLAB) {
            ret = extract16(s->divider, 8 * addr, 8);
        } else {
            if(s->fcr & UART_FCR_FE) {
                ret = fifo8_is_empty(&s->recv_fifo) ?
                            0 : fifo8_pop(&s->recv_fifo);
                if (fifo8_is_empty(&s->recv_fifo)) {
                    s->lsr &= ~(UART_LSR_DR | UART_LSR_BI);
                } else {
                    serial_rx_timeout_restart(
                        s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
                }
                s->timeout_ipending = 0;
            } else {
                ret = s->rbr;
                s->lsr &= ~(UART_LSR_DR | UART_LSR_BI);
            }
            serial_update_irq(s);
            if (!(s->mcr & UART_MCR_LOOP)) {
                /* in loopback mode, don't receive any data */
                qemu_chr_fe_accept_input(&s->chr);
            }
        }
        break;
    case 1:
        if (s->lcr & UART_LCR_DLAB) {
            ret = extract16(s->divider, 8 * addr, 8);
        } else {
            ret = s->ier;
        }
        break;
    case 2:
        ret = s->iir;
        if ((ret & UART_IIR_ID) == UART_IIR_THRI) {
            s->thr_ipending = 0;
            serial_update_irq(s);
        }
        break;
    case 3:
        ret = s->lcr;
        break;
    case 4:
        ret = s->mcr;
        break;
    case 5:
        ret = s->lsr;
        /* Clear break and overrun interrupts */
        if (s->lsr & (UART_LSR_BI | UART_LSR_OE)) {
            s->lsr &= ~(UART_LSR_BI | UART_LSR_OE);
            serial_update_irq(s);
        }
        break;
    case 6:
        if (s->mcr & UART_MCR_LOOP) {
            /* in loopback, the modem output pins are connected to the
               inputs */
            ret = (s->mcr & 0x0c) << 4;
            ret |= (s->mcr & 0x02) << 3;
            ret |= (s->mcr & 0x01) << 5;
        } else {
            if (s->poll_msl >= 0)
                serial_update_msl(s);
            ret = s->msr;
            /* Clear delta bits & msr int after read, if they were set */
            if (s->msr & UART_MSR_ANY_DELTA) {
                s->msr &= 0xF0;
                serial_update_irq(s);
            }
        }
        break;
    case 7:
        ret = s->scr;
        break;
    }
    trace_serial_read(addr, ret);
    return ret;
}

static int serial_can_receive(SerialState *s)
{
    if (s->reset_asserted || serial_clock_gated(s)) {
        return 0;
    }
    if(s->fcr & UART_FCR_FE) {
        if (!fifo8_is_full(&s->recv_fifo)) {
            /*
             * Advertise (fifo.itl - fifo.count) bytes when count < ITL, and 1
             * if above. If fifo_size - fifo.count is advertised the
             * effect will be to almost always fill the fifo completely before
             * the guest has a chance to respond, effectively overriding the ITL
             * that the guest has set.
             */
            return (fifo8_num_used(&s->recv_fifo) <= s->recv_fifo_itl) ?
                        s->recv_fifo_itl - fifo8_num_used(&s->recv_fifo) : 1;
        } else {
            return 0;
        }
    } else {
        return !(s->lsr & UART_LSR_DR);
    }
}

static void serial_receive_break(SerialState *s)
{
    s->rbr = 0;
    /* When the LSR_DR is set a null byte is pushed into the fifo */
    recv_fifo_put(s, '\0');
    s->lsr |= UART_LSR_BI | UART_LSR_DR;
    serial_update_irq(s);
}

/* There's data in recv_fifo and s->rbr has not been read for 4 char transmit times */
static void fifo_timeout_int (void *opaque) {
    SerialState *s = opaque;
    if (!fifo8_is_empty(&s->recv_fifo)) {
        s->timeout_ipending = 1;
        serial_update_irq(s);
    }
}

static int serial_can_receive1(void *opaque)
{
    SerialState *s = opaque;
    return serial_can_receive(s);
}

static void serial_receive1(void *opaque, const uint8_t *buf, int size)
{
    SerialState *s = opaque;

    if (s->wakeup) {
        qemu_system_wakeup_request(QEMU_WAKEUP_REASON_OTHER, NULL);
    }
    if(s->fcr & UART_FCR_FE) {
        int i;
        for (i = 0; i < size; i++) {
            recv_fifo_put(s, buf[i]);
        }
        s->lsr |= UART_LSR_DR;
        /* call the timeout receive callback in 4 char transmit time */
        serial_rx_timeout_restart(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    } else {
        if (s->lsr & UART_LSR_DR)
            s->lsr |= UART_LSR_OE;
        s->rbr = buf[0];
        s->lsr |= UART_LSR_DR;
    }
    serial_update_irq(s);
}

static void serial_event(void *opaque, QEMUChrEvent event)
{
    SerialState *s = opaque;

    if (event == CHR_EVENT_BREAK && !s->reset_asserted &&
        !(s->block_io_when_gated && serial_clock_gated(s))) {
        serial_receive_break(s);
    }
}

static int serial_pre_save(void *opaque)
{
    SerialState *s = opaque;
    s->fcr_vmstate = s->fcr;

    return 0;
}

static int serial_pre_load(void *opaque)
{
    SerialState *s = opaque;
    s->thr_ipending = -1;
    s->poll_msl = -1;
    s->reset_asserted = false;
    return 0;
}

static int serial_post_load(void *opaque, int version_id)
{
    SerialState *s = opaque;

    if (version_id < 3) {
        s->fcr_vmstate = 0;
    }
    if (s->thr_ipending == -1) {
        s->thr_ipending = ((s->iir & UART_IIR_ID) == UART_IIR_THRI);
    }

    if (s->tsr_retry > 0) {
        /* tsr_retry > 0 implies LSR.TEMT = 0 (transmitter not empty).  */
        if (s->lsr & UART_LSR_TEMT) {
            error_report("inconsistent state in serial device "
                         "(tsr empty, tsr_retry=%d", s->tsr_retry);
            return -1;
        }

        if (s->tsr_retry > MAX_XMIT_RETRY) {
            s->tsr_retry = MAX_XMIT_RETRY;
        }

        assert(s->watch_tag == 0);
        s->watch_tag = qemu_chr_fe_add_watch(&s->chr, G_IO_OUT | G_IO_HUP,
                                             serial_watch_cb, s);
    } else if (!clock_has_source(s->uartclk)) {
        /* tsr_retry == 0 implies LSR.TEMT = 1 (transmitter empty).  */
        if (!(s->lsr & UART_LSR_TEMT)) {
            error_report("inconsistent state in serial device "
                         "(tsr not empty, tsr_retry=0");
            return -1;
        }
    }

    s->last_break_enable = !!(s->lcr & UART_LCR_SB);
    /* Initialize fcr via setter to perform essential side-effects */
    serial_write_fcr(s, s->fcr_vmstate);
    serial_update_parameters(s);
    serial_update_tx(s);
    if (s->wire_lines) {
        qemu_set_irq(s->tx_line, s->tx_line_level);
    }
    return 0;
}

static bool serial_thr_ipending_needed(void *opaque)
{
    SerialState *s = opaque;

    if (s->ier & UART_IER_THRI) {
        bool expected_value = ((s->iir & UART_IIR_ID) == UART_IIR_THRI);
        return s->thr_ipending != expected_value;
    } else {
        /* LSR.THRE will be sampled again when the interrupt is
         * enabled.  thr_ipending is not used in this case, do
         * not migrate it.
         */
        return false;
    }
}

static const VMStateDescription vmstate_serial_thr_ipending = {
    .name = "serial/thr_ipending",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_thr_ipending_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_INT32(thr_ipending, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_tsr_needed(void *opaque)
{
    SerialState *s = opaque;
    return s->tsr_retry != 0;
}

static const VMStateDescription vmstate_serial_tsr = {
    .name = "serial/tsr",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_tsr_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(tsr_retry, SerialState),
        VMSTATE_UINT8(thr, SerialState),
        VMSTATE_UINT8(tsr, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_recv_fifo_needed(void *opaque)
{
    SerialState *s = opaque;
    return !fifo8_is_empty(&s->recv_fifo);

}

static bool serial_fifo_size_needed(void *opaque)
{
    SerialState *s = opaque;
    return s->fifo_size != UART_FIFO_LENGTH;
}

static const VMStateDescription vmstate_serial_fifo_size = {
    .name = "serial/fifo_size",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_fifo_size_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(fifo_size, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_serial_recv_fifo = {
    .name = "serial/recv_fifo",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_recv_fifo_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(recv_fifo, SerialState, 1, vmstate_fifo8, Fifo8),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_xmit_fifo_needed(void *opaque)
{
    SerialState *s = opaque;
    return !fifo8_is_empty(&s->xmit_fifo);
}

static const VMStateDescription vmstate_serial_xmit_fifo = {
    .name = "serial/xmit_fifo",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_xmit_fifo_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(xmit_fifo, SerialState, 1, vmstate_fifo8, Fifo8),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_fifo_timeout_timer_needed(void *opaque)
{
    SerialState *s = opaque;
    return timer_pending(s->fifo_timeout_timer);
}

static const VMStateDescription vmstate_serial_fifo_timeout_timer = {
    .name = "serial/fifo_timeout_timer",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_fifo_timeout_timer_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(fifo_timeout_timer, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_timeout_ipending_needed(void *opaque)
{
    SerialState *s = opaque;
    return s->timeout_ipending != 0;
}

static const VMStateDescription vmstate_serial_timeout_ipending = {
    .name = "serial/timeout_ipending",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_timeout_ipending_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_INT32(timeout_ipending, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_poll_needed(void *opaque)
{
    SerialState *s = opaque;
    return s->poll_msl >= 0;
}

static const VMStateDescription vmstate_serial_poll = {
    .name = "serial/poll",
    .version_id = 1,
    .needed = serial_poll_needed,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_INT32(poll_msl, SerialState),
        VMSTATE_TIMER_PTR(modem_status_poll, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_clock_needed(void *opaque)
{
    SerialState *s = opaque;
    return clock_has_source(s->uartclk);
}

static const VMStateDescription vmstate_serial_clock = {
    .name = "serial/clock",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_clock_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(uartclk, SerialState),
        VMSTATE_TIMER_PTR(xmit_timer, SerialState),
        VMSTATE_UINT64(tx_ticks, SerialState),
        VMSTATE_UINT64(tx_subns, SerialState),
        VMSTATE_UINT64(tx_period, SerialState),
        VMSTATE_UINT64(tx_last_ns, SerialState),
        VMSTATE_UINT64(rx_timeout_ticks, SerialState),
        VMSTATE_BOOL(tx_busy, SerialState),
        VMSTATE_UINT8(thr, SerialState),
        VMSTATE_UINT8(tsr, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_wire_lines_needed(void *opaque)
{
    return SERIAL(opaque)->wire_lines;
}

static const VMStateDescription vmstate_serial_wire_lines = {
    .name = "serial/wire-lines",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_wire_lines_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(tx_line_timer, SerialState),
        VMSTATE_UINT32(tx_line_level, SerialState),
        VMSTATE_UINT32(rx_line_level, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

static bool serial_reset_needed(void *opaque)
{
    return SERIAL(opaque)->reset_asserted;
}

static const VMStateDescription vmstate_serial_reset = {
    .name = "serial/reset",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serial_reset_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(reset_asserted, SerialState),
        VMSTATE_END_OF_LIST()
    }
};

const VMStateDescription vmstate_serial = {
    .name = "serial",
    .version_id = 3,
    .minimum_version_id = 2,
    .pre_save = serial_pre_save,
    .pre_load = serial_pre_load,
    .post_load = serial_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16_V(divider, SerialState, 2),
        VMSTATE_UINT8(rbr, SerialState),
        VMSTATE_UINT8(ier, SerialState),
        VMSTATE_UINT8(iir, SerialState),
        VMSTATE_UINT8(lcr, SerialState),
        VMSTATE_UINT8(mcr, SerialState),
        VMSTATE_UINT8(lsr, SerialState),
        VMSTATE_UINT8(msr, SerialState),
        VMSTATE_UINT8(scr, SerialState),
        VMSTATE_UINT8_V(fcr_vmstate, SerialState, 3),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_serial_fifo_size,
        &vmstate_serial_thr_ipending,
        &vmstate_serial_tsr,
        &vmstate_serial_recv_fifo,
        &vmstate_serial_xmit_fifo,
        &vmstate_serial_fifo_timeout_timer,
        &vmstate_serial_timeout_ipending,
        &vmstate_serial_poll,
        &vmstate_serial_clock,
        &vmstate_serial_wire_lines,
        &vmstate_serial_reset,
        NULL
    }
};

static void serial_reset(void *opaque)
{
    SerialState *s = opaque;
    g_clear_handle_id(&s->watch_tag, g_source_remove);

    s->rbr = 0;
    s->ier = 0;
    s->iir = UART_IIR_NO_INT;
    s->lcr = 0;
    s->lsr = UART_LSR_TEMT | UART_LSR_THRE;
    s->msr = UART_MSR_DCD | UART_MSR_DSR | UART_MSR_CTS;
    /* Default to 9600 baud, 1 start bit, 8 data bits, 1 stop bit, no parity. */
    s->divider = 0x0C;
    s->mcr = UART_MCR_OUT2;
    s->scr = 0;
    s->tsr_retry = 0;
    s->char_transmit_time = (NANOSECONDS_PER_SECOND / 9600) * 10;
    s->poll_msl = 0;

    s->timeout_ipending = 0;
    s->tx_busy = false;
    s->tx_ticks = 0;
    s->tx_subns = 0;
    s->tx_period = 0;
    s->rx_timeout_ticks = 0;
    s->tx_last_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_del(s->xmit_timer);
    timer_del(s->tx_line_timer);
    timer_del(s->fifo_timeout_timer);
    timer_del(s->modem_status_poll);

    fifo8_reset(&s->recv_fifo);
    fifo8_reset(&s->xmit_fifo);

    s->last_xmit_ts = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    s->thr_ipending = 0;
    s->last_break_enable = 0;
    serial_tx_line_set(s, 1);
    s->rx_line_level = 1;
    qemu_irq_lower(s->irq);

    serial_update_msl(s);
    s->msr &= ~UART_MSR_ANY_DELTA;
    if (clock_has_source(s->uartclk)) {
        serial_update_parameters(s);
    }
}

void serial_set_reset(void *opaque, int n, int level)
{
    SerialState *s = opaque;

    s->reset_asserted = level;
    if (level) {
        serial_reset(s);
        serial_write_fcr(s, 0);
    }
}

static int serial_be_change(void *opaque)
{
    SerialState *s = opaque;

    qemu_chr_fe_set_handlers(&s->chr, serial_can_receive1, serial_receive1,
                             serial_event, serial_be_change, s, NULL, true);

    serial_update_parameters(s);

    qemu_chr_fe_ioctl(&s->chr, CHR_IOCTL_SERIAL_SET_BREAK,
                      &s->last_break_enable);

    s->poll_msl = (s->ier & UART_IER_MSI) ? 1 : 0;
    serial_update_msl(s);

    if (s->poll_msl >= 0 && !(s->mcr & UART_MCR_LOOP)) {
        serial_update_tiocm(s);
    }

    if (s->watch_tag > 0) {
        g_source_remove(s->watch_tag);
        s->watch_tag = qemu_chr_fe_add_watch(&s->chr, G_IO_OUT | G_IO_HUP,
                                             serial_watch_cb, s);
    }

    return 0;
}

static void serial_realize(DeviceState *dev, Error **errp)
{
    SerialState *s = SERIAL(dev);

    if (s->fifo_size < 16 || s->fifo_size > 256 ||
        !is_power_of_2(s->fifo_size)) {
        error_setg(errp,
                   "serial fifo-size must be a power of two from 16 to 256");
        return;
    }

    s->modem_status_poll = timer_new_ns(QEMU_CLOCK_VIRTUAL, (QEMUTimerCB *) serial_update_msl, s);

    s->fifo_timeout_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, (QEMUTimerCB *) fifo_timeout_int, s);
    s->xmit_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, serial_xmit_timer, s);
    s->tx_line_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, serial_tx_line_end, s);
    qemu_register_reset(serial_reset, s);

    qemu_chr_fe_set_handlers(&s->chr, serial_can_receive1, serial_receive1,
                             serial_event, serial_be_change, s, NULL, true);
    fifo8_create(&s->recv_fifo, s->fifo_size);
    fifo8_create(&s->xmit_fifo, s->fifo_size);
}

static void serial_unrealize(DeviceState *dev)
{
    SerialState *s = SERIAL(dev);

    qemu_chr_fe_deinit(&s->chr, false);

    timer_free(s->modem_status_poll);

    timer_free(s->fifo_timeout_timer);
    timer_free(s->xmit_timer);
    timer_free(s->tx_line_timer);

    fifo8_destroy(&s->recv_fifo);
    fifo8_destroy(&s->xmit_fifo);

    qemu_unregister_reset(serial_reset, s);
}

const MemoryRegionOps serial_io_ops = {
    .read = serial_ioport_read,
    .write = serial_ioport_write,
    .valid = {
        .unaligned = 1,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static const Property serial_properties[] = {
    DEFINE_PROP_CHR("chardev", SerialState, chr),
    DEFINE_PROP_UINT32("baudbase", SerialState, baudbase, 115200),
    DEFINE_PROP_UINT32("fifo-size", SerialState, fifo_size, UART_FIFO_LENGTH),
    DEFINE_PROP_BOOL("wakeup", SerialState, wakeup, false),
    DEFINE_PROP_BOOL("wire-lines", SerialState, wire_lines, false),
};

static void serial_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    /* internal device for serialio/serialmm, not user-creatable */
    dc->user_creatable = false;
    dc->realize = serial_realize;
    dc->unrealize = serial_unrealize;
    device_class_set_props(dc, serial_properties);
}

static void serial_instance_init(Object *obj)
{
    SerialState *s = SERIAL(obj);

    s->uartclk = qdev_init_clock_in(DEVICE(obj), "uartclk", serial_clock_update,
                                    s, ClockPreUpdate | ClockUpdate);
    qdev_init_gpio_out_named(DEVICE(obj), &s->tx_line, "tx", 1);
    qdev_init_gpio_in_named(DEVICE(obj), serial_rx_line_set, "rx", 1);
}

static const TypeInfo serial_info = {
    .name = TYPE_SERIAL,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(SerialState),
    .class_init = serial_class_init,
    .instance_init = serial_instance_init,
};

static void serial_register_types(void)
{
    type_register_static(&serial_info);
}

type_init(serial_register_types)
