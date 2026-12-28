#ifndef __RESET_H__
#define __RESET_H__

#define CHARGE_STT_PIN      GPIO_Pin_0 // PA0

static inline void reset_jump()
{
	asm volatile("j 0x00");
}

void power_init();
void poweroff();
int batt_raw();
int charging_status();
int chip_temp_dC();
#define BATT_FULL_MV	4170	/* 100 %. A full battery reads 4.18 to 4.20 V */
int batt_raw2percent(int r);
int batt_raw2mv(int r);

#endif /* __RESET_H__ */
