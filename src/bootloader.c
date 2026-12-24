/* Into the chip's own USB bootloader without the button, for updates from the
 * web app and badgetool.
 *
 * The bootloader runs at every power-on and goes on to the firmware unless the
 * button on PB22 is held. So: leave a note in the register that survives a
 * reset, and reset (everything is as after power-on then). The very first
 * instructions of the start-up code (startup_CH583.S) see the note and come
 * here, instead of starting the firmware. This does what the bootloader's own
 * start-up code does, with its button check changed to say "held". Nothing is
 * erased: if nobody talks to it for some 10 s, it goes on to the firmware.
 *
 * It has to be that early: main() runs in user mode, which can't set mtvec and
 * mepc. And the bootloader's start-up code can't be used from here: it takes
 * its addresses from where it runs, which is address 0 only at power-on.
 *
 * The addresses are from the CH582's bootloader 2.40 itself. The idea is
 * jump_isprom() in ch32fun (https://github.com/cnlohr/ch32fun, MIT license). */
#include "CH58x_common.h"
#include "bootloader.h"

static const char fw_board[] = "4bit-fw board " FW_BOARD_NAME;

/* registers only: it overwrites the RAM this firmware uses */
__attribute__((naked, noreturn, used)) void bootloader_enter(void)
{
	asm volatile(
		/* its code and data go to RAM ... */
		"li a0, 0x780a4\n"
		"li a1, 0x20003800\n"
		"li a2, 0x20005c18\n"
		"1: lw t0, 0(a0)\n"
		"sw t0, 0(a1)\n"
		"addi a0, a0, 4\n"
		"addi a1, a1, 4\n"
		"bltu a1, a2, 1b\n"
		/* ... then zeros for the rest */
		"li a2, 0x200060c0\n"
		"2: sw zero, 0(a1)\n"
		"addi a1, a1, 4\n"
		"bltu a1, a2, 2b\n"
		/* the button check ends in 'andi a0, a0, 1; ret': make it 'li a0, 1' */
		"li a0, 0x200038be\n"
		"li a1, 0x4505\n"
		"sh a1, 0(a0)\n"
		"fence.i\n"
		".option push\n"
		".option norelax\n"
		"li gp, 0x20006410\n"
		".option pop\n"
		"li sp, 0x20008000\n"
		"li t0, 0x88\n"
		"csrs mstatus, t0\n"
		"li t0, 0x20003801\n"
		"csrw mtvec, t0\n"
		"li t0, 0x20004ebc\n"
		"csrw mepc, t0\n"
		"mret\n");
}

void bootloader_request(void)
{
	asm volatile("" : : "r"(fw_board));	/* keep it in the file */
	R8_GLOB_RESET_KEEP = BOOTLOADER_NOTE;
	SYS_ResetExecute();
}
