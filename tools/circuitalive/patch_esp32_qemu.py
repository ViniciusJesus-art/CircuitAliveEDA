#!/usr/bin/env python3
"""Apply the CircuitAlive co-simulation ABI to the pinned PICSimLab QEMU.

No guest firmware is patched. The ABI adds bounded observation/control of the
emulator, including a rational instruction-clock conversion instead of QEMU's
power-of-two nanoseconds per instruction. This remains functional CPU timing.
"""
from pathlib import Path
import sys

root = Path(sys.argv[1])

def replace(path, old, new):
    p = root / path
    text = p.read_text()
    if new in text:
        return
    if text.count(old) != 1:
        raise SystemExit(f"Unexpected pinned QEMU source: {path}: {old[:70]}")
    p.write_text(text.replace(old, new))

# GD25Q32/64 use SR2 bit 1 as QE. The upstream flash model advertises those
# chips but omits their SR2 read/write cases, causing stock Arduino QIO SDKs
# to fail flash initialization after a completely valid upload.
path = "hw/block/m25p80.c"
replace(path, "case MAN_WINBOND:\n            if (s->len > 1)",
        "case MAN_GIGADEVICE:\n        case MAN_WINBOND:\n            if (s->len > 1)")
replace(path, "case WRSR2:\n        switch (get_man(s)) {\n        case MAN_WINBOND:",
        "case WRSR2:\n        switch (get_man(s)) {\n        case MAN_GIGADEVICE:\n        case MAN_WINBOND:")
replace(path, "case MAN_WINBOND:\n            s->data[0] = (!!s->quad_enable) << 1;",
        "case MAN_GIGADEVICE:\n        case MAN_WINBOND:\n            s->data[0] = (!!s->quad_enable) << 1;")
replace(path, "case MAN_WINBOND:\n            s->needed_bytes = 2;\n            s->state = STATE_COLLECTING_VAR_LEN_DATA;",
        "case MAN_GIGADEVICE:\n        case MAN_WINBOND:\n            s->needed_bytes = 2;\n            s->state = STATE_COLLECTING_VAR_LEN_DATA;")
replace(path, "case MAN_WINBOND:\n            s->needed_bytes = 1;\n            s->state = STATE_COLLECTING_DATA;\n            s->pos = 0;",
        "case MAN_GIGADEVICE:\n        case MAN_WINBOND:\n            s->needed_bytes = 1;\n            s->state = STATE_COLLECTING_DATA;\n            s->pos = 0;")

path = "accel/tcg/icount-common.c"
if "static uint64_t ca_cpu_hz;" not in (root/path).read_text():
    replace(path, "static bool icount_sleep = true;", "static bool icount_sleep = true;\nstatic uint64_t ca_cpu_hz;\nvoid ca_esp32_clock_hz(uint64_t hz);\nvoid ca_esp32_clock_advance(int64_t ns);\nuint32_t ca_esp32_abi(void);\nuint32_t ca_esp32_abi(void) { return 1; }")
replace(path, "uint32_t ca_esp32_abi(void) { return 1; }", "uint32_t ca_esp32_abi(void) { return 2; }")
replace(path, "static uint64_t ca_cpu_hz;", "static uint64_t ca_cpu_hz;\nstatic int64_t ca_clock_limit = INT64_MAX;\nvoid ca_esp32_clock_deadline(int64_t ns);\nvoid ca_esp32_clock_deadline(int64_t ns) { qatomic_set_i64(&ca_clock_limit, ns); }")
# Re-arming a peripheral timer may invoke idle clock warping from inside a
# co-simulation callback. The grant timer has already been dequeued then;
# without an independent limit a UART RX timeout skips subsequent wire bits.
replace(path, "deadline = qemu_clock_deadline_ns_all(QEMU_CLOCK_VIRTUAL,\n                                          ~QEMU_TIMER_ATTR_EXTERNAL);",
        "deadline = qemu_clock_deadline_ns_all(QEMU_CLOCK_VIRTUAL,\n                                          ~QEMU_TIMER_ATTR_EXTERNAL);\n    if (ca_cpu_hz) {\n        int64_t remaining = MAX(0, qatomic_read_i64(&ca_clock_limit) - icount_get());\n        deadline = deadline < 0 ? remaining : MIN(deadline, remaining);\n    }")
replace(path, "return icount << qatomic_read(&timers_state.icount_time_shift);", "if (ca_cpu_hz) return muldiv64(icount, 1000000000ULL, ca_cpu_hz);\n    return icount << qatomic_read(&timers_state.icount_time_shift);")
replace(path, "int shift = qatomic_read(&timers_state.icount_time_shift);\n    return (count + (1 << shift) - 1) >> shift;", "if (ca_cpu_hz) {\n        int64_t limit = muldiv64(count, ca_cpu_hz, 1000000000ULL);\n        /* A fractional final CPU cycle is time, not permission to execute an\n         * extra instruction past the circuit grant. Reach the timer without\n         * running guest code, then let icount_prepare_for_run service it. */\n        if (count > 0 && limit == 0) ca_esp32_clock_advance(icount_get() + count);\n        return limit;\n    }\n    int shift = qatomic_read(&timers_state.icount_time_shift);\n    return (count + (1 << shift) - 1) >> shift;")
p = root / path
if "void ca_esp32_clock_hz(uint64_t hz)\n{" not in p.read_text():
    p.write_text(p.read_text() + """
/* CircuitAlive: preserve virtual time when firmware changes CPU frequency. */
void ca_esp32_clock_hz(uint64_t hz)
{
    if (!hz) return;
    int64_t before = icount_get();
    ca_cpu_hz = hz;
    int64_t after = icount_get();
    qatomic_set_i64(&timers_state.qemu_icount_bias,
        qatomic_read_i64(&timers_state.qemu_icount_bias) + before - after);
}
void ca_esp32_clock_advance(int64_t ns)
{
    int64_t now = icount_get();
    if (ns > now) qatomic_set_i64(&timers_state.qemu_icount_bias,
        qatomic_read_i64(&timers_state.qemu_icount_bias) + ns - now);
}
""")

path = "hw/xtensa/esp32_picsimlab.c"
replace(path, '#include "elf.h"', '#include "elf.h"\n#include "sysemu/cpu-timers.h"\nextern void ca_esp32_clock_hz(uint64_t);')
replace(path, "qdev_prop_set_int32(DEVICE(&s->frc_timer),", "ca_esp32_clock_hz(cpu_clk_freq);\n    qdev_prop_set_int32(DEVICE(&s->frc_timer),")
replace(path,
        '    I2CSlave* tmp105 = i2c_slave_create_simple(i2c_bus, "tmp105", 0x48);\n    object_property_set_int(OBJECT(tmp105), "temperature", 25 * 1000, &error_fatal);',
        '    /* CircuitAlive: external I2C devices exist only in the electrical circuit. */')
p = root / path
if "uint32_t ca_esp32_pin_drive(unsigned pin)" not in p.read_text():
    p.write_text(p.read_text() + """
/* CircuitAlive ABI. Called only while the MCU is at an electrical fence. */
uint32_t ca_esp32_pin_drive(unsigned pin);
void ca_esp32_input(unsigned pin, unsigned level);
int ca_esp32_memory(unsigned address, unsigned char *data, unsigned length, int write);
uint32_t ca_esp32_register(unsigned core, unsigned reg, uint32_t value, int write);
uint32_t ca_esp32_pin_drive(unsigned pin)
{
    if (!global_s || pin >= 40) return 0;
    Esp32GpioState *s = &global_s->gpio;
    bool enable = pin < 32 ? ((s->gpio_enable >> pin)&1) : ((s->gpio_enable1 >> (pin-32))&1);
    bool value = pin < 32 ? ((s->gpio_out >> pin)&1) : ((s->gpio_out1 >> (pin-32))&1);
    uint32_t mux = global_s->iomux.muxgpios[pin];
    if (!enable || pin >= 34) return (mux & (1<<8)) ? 3 : (mux & (1<<7)) ? 4 : 0;
    if ((s->gpio_pin[pin]&4) && value) return (mux & (1<<8)) ? 3 : 0;
    return value ? 2 : 1;
}
void ca_esp32_input(unsigned pin, unsigned level)
{
    if (global_s && pin < 40 && pin_irq[pin+1]) qemu_set_irq(pin_irq[pin+1], level != 0);
}
int ca_esp32_memory(unsigned address, unsigned char *data, unsigned length, int write)
{
    if (!global_s || length > 16384) return -1;
    return cpu_memory_rw_debug(CPU(&global_s->cpu[0]), address, data, length, write != 0);
}
uint32_t ca_esp32_register(unsigned core, unsigned reg, uint32_t value, int write)
{
    if (!global_s || core >= 2 || reg > 20) return 0;
    CPUXtensaState *env = &global_s->cpu[core].env;
    uint32_t *p = reg < 16 ? &env->regs[reg] : reg == 16 ? &env->pc :
        reg == 17 ? &env->sregs[PS] : reg == 18 ? &env->sregs[SAR] :
        reg == 19 ? &env->sregs[WINDOW_BASE] : &env->sregs[WINDOW_START];
    if (write) *p = value;
    return *p;
}
""")

replace("include/hw/ssi/esp32_spi.h", "    uint32_t ctrl2_reg;", "    uint32_t ctrl2_reg;\n    uint32_t ca_clock_reg;")
replace("hw/ssi/esp32_spi.c", "    case A_SPI_USER:\n        r = s->user_reg;", "    case 0x18:\n        r = s->ca_clock_reg;\n        break;\n    case A_SPI_USER:\n        r = s->user_reg;")
replace("hw/ssi/esp32_spi.c", "    case A_SPI_USER:\n        s->user_reg = value;", "    case 0x18:\n        s->ca_clock_reg = value;\n        break;\n    case A_SPI_USER:\n        s->user_reg = value;")
p = root / "hw/xtensa/esp32_picsimlab.c"
if "int ca_esp32_hold(int hold)" not in p.read_text():
    p.write_text(p.read_text() + """
int ca_esp32_hold(int hold);
int ca_esp32_hold(int hold)
{
    if (qemu_in_vcpu_thread()) return 0;
    if (hold) pause_all_vcpus(); else resume_all_vcpus();
    return 1;
}
""")
if "uint32_t ca_esp32_bus_parameter(unsigned spi" not in p.read_text():
    p.write_text(p.read_text() + """
uint32_t ca_esp32_bus_parameter(unsigned spi, unsigned bus, unsigned field);
uint32_t ca_esp32_bus_parameter(unsigned spi, unsigned bus, unsigned field)
{
    if (!global_s || bus >= 2) return 0;
    if (!spi) {
        Esp32I2CState *s = &global_s->i2c[bus];
        return field == 0 ? s->high_period_reg : s->low_period_reg;
    }
    Esp32SpiState *s = &global_s->spi[bus + 2];
    return field == 0 ? s->ca_clock_reg : field == 1 ? s->user_reg :
        field == 2 ? s->pin_reg : s->ctrl_reg;
}
""")

if "int ca_esp32_network_init(void)" not in p.read_text():
    p.write_text(p.read_text() + """
/* A hub backend is replaced by bounded, synchronous in-memory queues. The
 * emulator has no socket/NAT transport and no dependency on host packet time. */
typedef struct { int length; int64_t at; uint8_t bytes[1518]; } CaFrame;
static CaFrame ca_frames[32];
static unsigned ca_head, ca_count;
static bool ca_overflow;
static NetClientState *ca_net;
static NetClientInfo ca_net_info;
static ssize_t ca_network_receive(NetClientState *nc, const uint8_t *bytes, size_t size)
{
    if (size < 14 || size > 1518 || ca_count == 32) { ca_overflow = true; return size; }
    CaFrame *frame = &ca_frames[(ca_head + ca_count++) % 32];
    frame->length = size; frame->at = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    memcpy(frame->bytes, bytes, size);
    return size;
}
int ca_esp32_network_init(void);
int ca_esp32_network_input(const uint8_t *bytes, unsigned size);
int ca_esp32_network_pop(uint8_t *bytes, unsigned capacity, int64_t deadline, int64_t *at);
int ca_esp32_network_init(void)
{
    ca_net = qemu_find_netdev("ca");
    if (!ca_net || !ca_net->peer) return -1;
    ca_net_info = *ca_net->info;
    ca_net_info.receive = ca_network_receive; ca_net_info.receive_iov = NULL;
    ca_net_info.can_receive = NULL;
    ca_net->info = &ca_net_info;
    return 0;
}
int ca_esp32_network_input(const uint8_t *bytes, unsigned size)
{
    if (!ca_net || size < 14 || size > 1518) return -1;
    if (!qemu_can_send_packet(ca_net)) return 0;
    qemu_send_packet(ca_net, bytes, size);
    return 1;
}
int ca_esp32_network_pop(uint8_t *bytes, unsigned capacity, int64_t deadline, int64_t *at)
{
    if (ca_overflow) return -2;
    if (!ca_count || ca_frames[ca_head].at > deadline) return 0;
    CaFrame *frame = &ca_frames[ca_head];
    if (capacity < frame->length) return -1;
    int length = frame->length; *at = frame->at;
    memcpy(bytes, frame->bytes, length);
    ca_head = (ca_head + 1) % 32; --ca_count;
    return length;
}
""")

# Also upgrade an already patched checkout; an empty original hub otherwise
# reports receive backpressure forever, before the in-memory sink can see data.
replace("hw/xtensa/esp32_picsimlab.c",
        "ca_net_info.receive = ca_network_receive; ca_net_info.receive_iov = NULL;",
        "ca_net_info.receive = ca_network_receive; ca_net_info.receive_iov = NULL;\n    ca_net_info.can_receive = NULL;")
