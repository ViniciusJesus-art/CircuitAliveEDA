/* Original bare-metal Xtensa regression firmware. GPL-3.0-or-later. */
#ifdef CA_ESP8266
#define REG(address) (*(volatile unsigned*)(address))
void _start(void)
{
    REG(0x60000838)=0; /* GPIO2 IO_MUX */
    REG(0x60000310)=4; /* output enable */
    REG(0x60000304)=4;
    REG(0x3ffe9000)=0x82660001;
    for(;;)__asm__ volatile("waiti 0");
}
#else
#define REG(address) (*(volatile unsigned*)(address))
void _start(void)
{
    /* This minimal application has no SDK watchdog service. Disable the boot
       watchdogs through their real protected registers before sleeping. */
    REG(0x3ff480a4)=0x50d83aa1;
    REG(0x3ff4808c)=0;
    REG(0x3ff5f064)=0x50d83aa1;
    REG(0x3ff5f048)=0;
    REG(0x3ff60064)=0x50d83aa1;
    REG(0x3ff60048)=0;
    REG(0x3ff44538)=256; /* GPIO2 matrix selects GPIO latch */
    REG(0x3ff44024)=4;
    REG(0x3ff44008)=4;
    REG(0x3ffb0000)=0x00320001;
    for(;;)__asm__ volatile("waiti 0");
}
#endif
