#include "CH58xBLE_LIB.h"
#include "button.h"
#include "plug.h"
#include <stdbool.h>

#define DEBOUNCE_HIGH_THRES (200) // 0-255
#define DEBOUNCE_LOW_THRES  (55)  // 0-255
#define LONGPRESS_THRES     (25)  // Hz
#define BUTTON_SCAN_FREQ    (50)  // Hz
#define COMBO_THRES         (50)  // ticks both keys held, 1 s

static volatile void (*onePressHandler[KEY_INDEX])(void) = { NULL };
static volatile void (*longPressHandler[KEY_INDEX])(void) = { NULL };

static volatile bool onePressPending[KEY_INDEX] = { false };
static volatile bool longPressPending[KEY_INDEX] = { false };

/* KEY1 + KEY2 held together. While both are down, each key is blocked from
 * its own short and long press until that key is released, so the combo
 * never also changes the slot, the brightness or opens the menu. */
static void (*comboHandler)(void) = NULL;
static volatile bool comboPending = false;
static volatile bool blocked[KEY_INDEX] = { false };

/* main.c: while streaming, any key ends the stream and does nothing else */
extern volatile int streaming_enabled;
void stream_key(void);

static tmosTaskID button_task_id = INVALID_TASK_ID;
#define BTN_PRESS (1 << 0)
static uint16_t btn_task(tmosTaskID, uint16_t);

void btn_init()
{
	GPIOA_ModeCfg(KEY1_PIN, GPIO_ModeIN_PD);
	GPIOB_ModeCfg(KEY2_PIN, GPIO_ModeIN_PU);

	TMR3_TimerInit(FREQ_SYS/BUTTON_SCAN_FREQ);
	TMR3_ITCfg(ENABLE, TMR0_3_IT_CYC_END);
	PFIC_EnableIRQ(TMR3_IRQn);
}

void btn_init_task(void)
{
	/* The scan runs from early boot, before there is a task to hand presses
	 * to, so the press that woke the badge (usually long enough to count as
	 * a long press) and any key on the charging screen were left pending
	 * and fired along with the next real press: KEY1 short in a demo
	 * exited to the menu and the stale long press then selected the menu
	 * item. Drop them, and ignore a key still held until it's released. */
	comboPending = false;
	for (int i = 0; i < KEY_INDEX; i++) {
		onePressPending[i] = false;
		longPressPending[i] = false;
		blocked[i] = true;	/* cleared by the scan once the key is up */
	}
	button_task_id = TMOS_ProcessEventRegister(btn_task);
	plug_init(button_task_id);
}

void btn_onOnePress(int key, void (*handler)(void))
{
	if (key >= KEY_INDEX) return;
	onePressHandler[key] = handler;
}

void btn_onLongPress(int key, void (*handler)(void))
{
	if (key >= KEY_INDEX) return;
	longPressHandler[key] = handler;
}

void btn_onCombo(void (*handler)(void))
{
	comboHandler = handler;
}

void btn_tick(void)
{
	if (comboPending) {
		comboPending = false;
		if (comboHandler) comboHandler();
	}
	if (streaming_enabled) {
		bool any = false;
		for (int i = 0; i < KEY_INDEX; i++) {
			any |= onePressPending[i] || longPressPending[i];
			onePressPending[i] = longPressPending[i] = false;
		}
		if (any)
			stream_key();
		return;
	}
	if (plug_on) {		/* a button ends that animation, nothing else */
		for (int i = 0; i < KEY_INDEX; i++)
			onePressPending[i] = longPressPending[i] = false;
		plug_stop();
		return;
	}
	for (int i = 0; i < KEY_INDEX; i++) {
		if (onePressPending[i]) {
			onePressPending[i] = false;
			if (onePressHandler[i]) onePressHandler[i]();
		}
		if (longPressPending[i]) {
			longPressPending[i] = false;
			if (longPressHandler[i]) longPressHandler[i]();
		}
	}
}

static uint16_t btn_task(tmosTaskID id, uint16_t events)
{

	if(events & SYS_EVENT_MSG) {
		uint8 *pMsg = tmos_msg_receive(button_task_id);
		if(pMsg != NULL)
		{
			tmos_msg_deallocate(pMsg);
		}
		return (events ^ SYS_EVENT_MSG);
	}

	if (events & BTN_PRESS) {
		btn_tick();
		return (events ^ BTN_PRESS);
	}

	return plug_events(events);
}


__HIGH_CODE
static int debounce(int key, int is_press)
{
	static int y[KEY_INDEX], flag[KEY_INDEX];
	if (key >= KEY_INDEX) return 0;
	
	// RC filter
	y[key] -=  y[key] >> 2;
	y[key] += is_press ? 0x3F : 0;

	// Schmitt trigger
	if ((y[key] > DEBOUNCE_HIGH_THRES) && (flag[key] == 0))
		flag[key] = 1;
	if ((y[key] < DEBOUNCE_LOW_THRES) && (flag[key] == 1))
		flag[key] = 0;

	return flag[key];
}

__HIGH_CODE
static void check(int k, int down)
{
	static int hold[KEY_INDEX], is_longpress[KEY_INDEX];
	if (k >= KEY_INDEX) return; // TODO: assert instead

	if (down) {
		hold[k]++;
		if (hold[k] >= LONGPRESS_THRES && is_longpress[k] == 0) {
			is_longpress[k] = 1;
			if (!blocked[k]) {
				longPressPending[k] = true;
				if (button_task_id != INVALID_TASK_ID) {
					tmos_set_event(button_task_id, BTN_PRESS);
				}
			}
		}
	} else {
		if (hold[k] > 0 && hold[k] < LONGPRESS_THRES && !blocked[k]) {
			onePressPending[k] = true;
			if (button_task_id != INVALID_TASK_ID) {
				tmos_set_event(button_task_id, BTN_PRESS);
			}
		}
		is_longpress[k] = 0;
		hold[k] = 0;
		blocked[k] = false;
	}
}

__HIGH_CODE
static void check_keys()
{
	static int combo_hold;
	int down[KEY_INDEX];

	for (int k=0; k<KEY_INDEX; k++) {
		down[k] = debounce(k, isPressed(k));
	}

	if (down[KEY1] && down[KEY2]) {
		blocked[KEY1] = true;
		blocked[KEY2] = true;
		/* Not before btn_init_task(): the scan runs from early boot, and a
		 * combo held on the charging screen would stay pending and switch
		 * the badge off at the next ordinary key press. */
		if (++combo_hold == COMBO_THRES
		    && button_task_id != INVALID_TASK_ID) {
			comboPending = true;
			tmos_set_event(button_task_id, BTN_PRESS);
		}
	} else {
		combo_hold = 0;
	}

	for (int k=0; k<KEY_INDEX; k++) {
		check(k, down[k]);
	}
}

__INTERRUPT
__HIGH_CODE
void TMR3_IRQHandler(void)
{
	if (TMR3_GetITFlag(TMR0_3_IT_CYC_END)) {		
		check_keys();
		TMR3_ClearITFlag(TMR0_3_IT_CYC_END);
	}
}
