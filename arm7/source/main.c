// SPDX-License-Identifier: Zlib
//
// The ARM7 side: input, sound, Wi-Fi hardware. This is BlocksDS' default core
// plus one line that keeps the DS mode Wi-Fi receiver awake.
//
// Copyright (C) 2005 Michael Noland (joat)
// Copyright (C) 2005 Jason Rogers (Dovoto)
// Copyright (C) 2005-2015 Dave Murphy (WinterMute)
// Copyright (C) 2023 Antonio Niño Díaz

#include <dswifi7.h>
#include <nds.h>

// Post-beacon counter of the DS Wi-Fi hardware. It counts down once per
// millisecond and is only re-armed by the beacon timer, which stays idle for a
// client. After 65.5 seconds it runs out; in melonDS that puts the receiver to
// sleep for good. DSWiFi writes the same value once when it starts.
// REG_POWERCNT bit 1 powers the DS Wi-Fi block.
#define W_POST_BEACON (*(vu16 *)0x04808134)

static volatile bool exit_loop = false;

static void power_button_callback(void) { exit_loop = true; }

static void vblank_handler(void)
{
    static int count;
    inputGetAndSend();
    if (++count == 60)
    {
        count = 0;
        if (REG_POWERCNT & BIT(1))
            W_POST_BEACON = 0xFFFF;
    }
}

int main(void)
{
    enableSound();
    readUserSettings();
    ledBlink(0);
    touchInit();

    irqInit();
    fifoInit();
    systemCounterSetup();
    installWifiFIFO();
    installSoundFIFO();
    installSystemFIFO();

    setPowerButtonCB(power_button_callback);
    initClockIRQSystemTask();

    irqSet(IRQ_VBLANK, vblank_handler);
    irqEnable(IRQ_VBLANK);

    while (!exit_loop)
    {
        // The customary way back to the loader
        const uint16_t mask = KEY_SELECT | KEY_START | KEY_L | KEY_R;
        if ((~REG_KEYINPUT & mask) == mask)
            exit_loop = true;
        cothread_yield_irq(IRQ_VBLANK);
    }
    return 0;
}
