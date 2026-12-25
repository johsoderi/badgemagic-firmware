#include "rtc.h"
#include <CH58x_common.h>

#include "power.h"
#include "button.h"
#include "leddrv.h"
#include "debug.h"

void poweroff()
{
	/* Stop the LED scan before anything else. The TMR0 ISR keeps re-driving
	 * the charlieplex pins, so idling here with it running and then cutting
	 * power mid-scan leaves whichever column was lit stuck on at full
	 * brightness. */
	PFIC_DisableIRQ(TMR0_IRQn);
	leds_releaseall();

	/* the time off starts from the crystal's time and is noted, see rtc.c */
	rtc_poweroff();

	/* On 2-key hardware OFF is chosen with a KEY1 long-press, so KEY1 is
	 * still held down right here. Arming a rising-edge wake on it would
	 * fire immediately and reboot the badge, so wait for release first.
	 * 4-key boards select with KEY3, which is why upstream never hit this. */
	GPIOA_ModeCfg(KEY1_PIN, GPIO_ModeIN_PD);
	while (isPressed(KEY1))
		DelayMs(10);
	DelayMs(100);   /* debounce the release */

	/* Read before the pins go floating below. */
	int was_charging = charging_status();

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
	if (!was_charging) {
		GPIOA_ModeCfg(CHARGE_STT_PIN, GPIO_ModeIN_PU);
		GPIOA_ITModeCfg(CHARGE_STT_PIN, GPIO_ITMode_FallEdge);
	}
	/* Drop any edge latched while the menu key was being released. */
	GPIOA_ClearITFlagBit(KEY1_PIN | CHARGE_STT_PIN);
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

#define ZERO_PERCENT_THRES      (3.3)
#define _100_PERCENT_THRES      (4.2)
#define ADC_MAX_VAL             (4096.0) // 12 bit
#define ADC_MAX_VOLT            (2.1)   // Volt
#define R1                      (182.0) // kOhm
#define R2                      (100.0) // kOhm
#define PERCENT_RANGE           (_100_PERCENT_THRES - ZERO_PERCENT_THRES)
#define VOLT_DIV(v)             ((v) / (R1 + R2) * R2) // Voltage divider
#define VOLT_DIV_INV(v)         ((v) / R2 * (R1 + R2)) // .. Inverse
#define ADC2VOLT(raw)           ((raw) / ADC_MAX_VAL * ADC_MAX_VOLT)
#define VOLT2ADC(volt)          ((volt) / ADC_MAX_VOLT * ADC_MAX_VAL)

/* Battery voltage in mV from a batt_raw() value. uint32: raw * 592200
 * gets close to INT32_MAX at a full cell. */
int batt_raw2mv(int r)
{
	if (r < 0) r = 0;
	return (int)((uint32_t)r * (uint32_t)(ADC_MAX_VOLT * 1000)
		* (uint32_t)(R1 + R2) / (uint32_t)R2 / (uint32_t)ADC_MAX_VAL);
}

int batt_raw2percent(int r)
{
	float vadc = ADC2VOLT(r);
	float vbat = VOLT_DIV_INV(vadc);
	float strip = vbat - ZERO_PERCENT_THRES;
	if (strip < PERCENT_RANGE) {
		// Negative values meaning the battery is not connected or died
		return (int)(strip / PERCENT_RANGE * 100.0);
	}
	return 100;
}
