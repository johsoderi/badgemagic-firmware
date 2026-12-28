#include "rtc.h"
#include <CH58x_common.h>

#include "power.h"
#include "pet.h"
#include "button.h"
#include "leddrv.h"
#include "debug.h"
#include "plug.h"

void poweroff()
{
	/* Stop the LED scan before anything else. The TMR0 ISR keeps re-driving
	 * the charlieplex pins, so idling here with it running and then cutting
	 * power mid-scan leaves whichever column was lit stuck on at full
	 * brightness. */
	PFIC_DisableIRQ(TMR0_IRQn);
	leds_releaseall();

	pet_save();
	/* the time off starts from the crystal's time and is noted, see rtc.c */
	rtc_poweroff();

	/* On 2-key hardware OFF is chosen with a KEY1 long-press, so KEY1 is
	 * still held down right here. Arming a rising-edge wake on it would
	 * fire immediately and reboot the badge, so wait for release first.
	 * 4-key boards select with KEY3, which is why upstream never hit this. */
	GPIOA_ModeCfg(KEY1_PIN, GPIO_ModeIN_PD);
	/* On a charger or a computer? Looked at for a while, with the LEDs off: the
	 * charger may start or stop then. (And it debounces the release.) */
	int powered = 0;
	for (int n = 0; n < 50; n++) {
		if (isPressed(KEY1))
			n = 0;
		powered |= charging_status() || !usb_asleep();
		DelayMs(10);
	}

	/* The sleep below ends with a restart, and any interrupt that waits ends it,
	 * not only the pins set up here. A charger that joins the USB wires kept
	 * USB's coming: the badge came straight back. So USB off, and all of them. */
	uint32_t irq;
	SYS_DisableAllIrq(&irq);
	R8_USB_CTRL = 0;
	R8_UDEV_CTRL = RB_UD_PD_DIS;
	R16_PIN_ANALOG_IE &= ~(RB_PIN_USB_IE | RB_PIN_USB_DP_PU);
	R8_USB_INT_FG = 0xff;

	// Stop wasting energy
	GPIOA_ModeCfg(GPIO_Pin_All, GPIO_ModeIN_Floating);
	GPIOB_ModeCfg(GPIO_Pin_All, GPIO_ModeIN_Floating);

	// Configure wake-up
	GPIOA_ModeCfg(KEY1_PIN, GPIO_ModeIN_PD);
	GPIOA_ITModeCfg(KEY1_PIN, GPIO_ITMode_RiseEdge);
	/* Charging starting (CHRG falls) wakes the badge, so plugging it in
	 * switches it on. But switched off while already charging, it came
	 * straight back up within a second: the charger's CHRG line gives a
	 * falling edge once the load is gone. Then only the button wakes it. */
	if (!powered) {
		GPIOA_ModeCfg(CHARGE_STT_PIN, GPIO_ModeIN_PU);
		GPIOA_ITModeCfg(CHARGE_STT_PIN, GPIO_ITMode_FallEdge);
	}
	/* Drop any edge latched while the menu key was being released. */
	GPIOA_ClearITFlagBit(KEY1_PIN | CHARGE_STT_PIN);
	PFIC->IPRR[0] = PFIC->IPRR[1] = 0xffffffff;	/* nor what waits already */
	PFIC_EnableIRQ(GPIO_A_IRQn);
	PWR_PeriphWakeUpCfg(ENABLE, RB_SLP_GPIO_WAKE, Long_Delay);

	/* Good bye */
	LowPower_Shutdown(0);
}

/* Upstream measured this but never applied it; WCH's samples add it to
 * every conversion. */
static int16_t adc_calib;

void power_init()
{
	rtc_calibrate_lsi();
	GPIOA_ModeCfg(GPIO_Pin_5, GPIO_ModeIN_Floating);
	ADC_ExtSingleChSampInit(SampleFreq_3_2, ADC_PGA_0);

	adc_calib = ADC_DataCalib_Rough();
	PRINT("RoughCalib_Value = %d \n", adc_calib);

	ADC_ChannelCfg(1);
}

/* The ADC is read from the main loop (BLE battery level, BLE replies, the
 * charging screen) and from the USB interrupt (USB replies). The temperature
 * reading switches the ADC to another input, so a USB request landing in the
 * middle of a main-loop reading leaves it with samples from the wrong input.
 * Every reading bumps adc_seq when it is done; a reading that sees it move
 * while it ran was interrupted and starts over. The USB interrupt is never
 * interrupted by the main loop, so its readings always count. Masking the USB
 * interrupt instead made Bluetooth replies time out under USB load. */
static volatile uint32_t adc_seq;

#define ADC_TRIES 5

/* Selects its input itself: from the USB interrupt it can land in the middle
 * of a main-loop temperature reading, with the ADC on the sensor. */
static int batt_raw_once()
{
	int ret = 0;

	ADC_ExtSingleChSampInit(SampleFreq_3_2, ADC_PGA_0);
	ADC_ChannelCfg(1);
	ADC_ExcutSingleConver();	/* first one after switching is off */
	for(int i = 0; i < 20; i++)
		ret += ADC_ExcutSingleConver() + adc_calib;
	return ret / 20;
}

int batt_raw()
{
	int ret;
	for (int i = 0; i < ADC_TRIES; i++) {
		uint32_t seen = adc_seq;
		ret = batt_raw_once();
		if (adc_seq++ == seen)
			break;
	}
	return ret;
}

/* Chip (die) temperature in tenths of a degree C from the internal sensor.
 * Uses the factory calibration at ROM_CFG_TMP_25C like the SDK's
 * adc_to_temperature_celsius(), but keeps one decimal. The ADC is shared
 * with the battery reading, so it is set back to that afterwards. */
static int temp_sum_once()
{
	int sum = 0;

	ADC_InterTSSampInit();
	ADC_ExcutSingleConver();	/* first one after switching is off */
	for (int i = 0; i < 16; i++)
		sum += ADC_ExcutSingleConver();
	ADC_DisableTSPower();

	ADC_ExtSingleChSampInit(SampleFreq_3_2, ADC_PGA_0);
	ADC_ChannelCfg(1);
	return sum;
}

int chip_temp_dC()
{
	uint32_t c25 = *((PUINT32)ROM_CFG_TMP_25C);
	int t_cal = (c25 >> 16) & 0xFFFF;
	int adc_cal = c25 & 0xFFFF;
	int sum;

	for (int i = 0; i < ADC_TRIES; i++) {
		uint32_t seen = adc_seq;
		sum = temp_sum_once();
		if (adc_seq++ == seen)
			break;
	}

	/* from the sum, not the averaged value: 2.7 ADC steps per degree, so
	 * averaging first would round to ~0.4 C steps */
	return (t_cal ? t_cal : 25) * 10 + (sum - 16 * adc_cal) * 100 / (27 * 16);
}

/* The pin is set up only when it isn't yet, and with interrupts off: that writes
 * the registers of all of port A, and the LED interrupt changes them thousands of
 * times a second. When it came in between, its change was undone: LEDs stayed lit
 * or got the high current, seen as bright bars while a program asked for the
 * status over and over. */
int charging_status()
{
	if ((R32_PA_DIR | R32_PA_PD_DRV | ~R32_PA_PU) & CHARGE_STT_PIN) {
		uint32_t irq;
		SYS_DisableAllIrq(&irq);
		GPIOA_ModeCfg(CHARGE_STT_PIN, GPIO_ModeIN_PU);
		SYS_RecoverIrq(irq);
	}
	return GPIOA_ReadPortPin(CHARGE_STT_PIN) == 0;
}

#define ADC_MAX_VAL             (4096.0) // 12 bit
#define ADC_MAX_VOLT            (2.1)   // Volt
#define R1                      (182.0) // kOhm
#define R2                      (100.0) // kOhm

/* Battery voltage in mV from a batt_raw() value. uint32: raw * 592200
 * gets close to INT32_MAX at a full cell. */
int batt_raw2mv(int r)
{
	if (r < 0) r = 0;
	return (int)((uint32_t)r * (uint32_t)(ADC_MAX_VOLT * 1000)
		* (uint32_t)(R1 + R2) / (uint32_t)R2 / (uint32_t)ADC_MAX_VAL);
}

/* 0 % is 3.3 V, 100 % is BATT_FULL_MV, with even steps between. (100 % was 4.2 V,
 * and shown from 4.17 V on: it jumped from 96 to 100.) Whole numbers (mV * 4096):
 * the only decimal ones in the firmware were here, and cost 5 KB of flash.
 * r * 5922 is r * 2100 mV * 2.82 */
int batt_raw2percent(int r)
{
	// Negative values meaning the battery is not connected or died
	int p = (r * 5922 - 3300 * 4096) * 10 / ((BATT_FULL_MV - 3300) / 10 * 4096);
	return p > 100 ? 100 : p;
}
