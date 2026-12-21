; SPDX-License-Identifier: GPL-3.0-or-later
; ATmega328P / 16 MHz: D13 output HIGH; wait forever.
ldi r16, 0x20
out 0x04, r16
out 0x05, r16
here: rjmp here
