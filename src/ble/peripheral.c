#include "CH58xBLE_LIB.h"
#include "setup.h"
#include "../config.h"
#include "../legacyctrl.h"
#include "../debug.h"

#define ADV_UUID    (0xFEE0)

static uint8 taskid = INVALID_TASK_ID;

typedef struct
{
	uint16 connHandle; // Connection handle of current connection
	uint16 connInterval;
	uint16 connSlaveLatency;
	uint16 connTimeout;
} peripheralConnItem_t;

#define SBP_PARAM_UPDATE_DELAY 1600 // Parameter update delay (unit of 0.625ms)

/* Connection and advertising intervals, latency, supervision timeout and
 * radio power come from badge_cfg.ble_link and
 * can be changed at runtime, see ble_link_changed(). The defaults are
 * 15-30 ms and a 4 s timeout. Upstream advertised 7.5-625 ms and never asked
 * for anything on the live link, so Windows picked a slow interval and BLE
 * streaming ran at ~2 fps. Its 1 s timeout, once it was actually requested,
 * was shorter than the gaps that lit LEDs can cause (see LED_TICK in main.c)
 * and links dropped within seconds. */

#define SBP_PARAM_UPDATE_EVT 0x0001
#define LINK_CHANGED_EVT     0x0002

// GAP - Advertisement data (max size = 31 bytes)
// keep short, save energy, save the planet
static uint8 advertData[] = {
	0x02, // section length
	GAP_ADTYPE_FLAGS,
	GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,

	// advertise UUID
	0x03, // section length
	GAP_ADTYPE_16BIT_MORE,
	LO_UINT16(ADV_UUID),
	HI_UINT16(ADV_UUID)
};

// Connection item list
static peripheralConnItem_t conn_list;

/* Advertising is being switched off to restart it with a new interval */
static uint8_t adv_restart;

static void initConn(peripheralConnItem_t *conn)
{
	conn->connHandle = GAP_CONNHANDLE_INIT;
	conn->connInterval = 0;
	conn->connSlaveLatency = 0;
	conn->connTimeout = 0;
}

static void processTMOSMsg(tmos_event_hdr_t *pMsg)
{
	switch(pMsg->event) {
		default:
			break;
	}
}

/* Whether we should be advertising when no client is connected. Upstream
 * re-enabled advertising on every disconnect, so after one BT-PAIRING visit
 * the badge stayed visible until reboot even with ble_always_on off. */
static uint8_t adv_wanted;

/* Set from the BT-PAIRING menu: lets the current client in without pairing
 * until it disconnects. */
static uint8_t sec_bypass;

static void enable_advertising(uint8_t enable)
{
	GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(uint8), &enable);
}

static void link_onEstablished(gapRoleEvent_t *pe)
{
	gapEstLinkReqEvent_t *e = (gapEstLinkReqEvent_t *)pe;

	// If already connected
	if(conn_list.connHandle != GAP_CONNHANDLE_INIT) {
		// Only allow 1 connection, so the new connection will be dropped:
		GAPRole_TerminateLink(e->connectionHandle);
		return;
	}
	conn_list.connHandle = e->connectionHandle;
	conn_list.connInterval = e->connInterval;
	conn_list.connSlaveLatency = e->connLatency;
	conn_list.connTimeout = e->connTimeout;
	enable_advertising(FALSE);
	/* Ask for the faster interval once service discovery has settled, like
	 * WCH's peripheral sample. (Upstream sent this request to the second
	 * link it had just dropped, never to the live one.) */
	tmos_start_task(taskid, SBP_PARAM_UPDATE_EVT, SBP_PARAM_UPDATE_DELAY);
}

static void link_onTerminated(gapRoleEvent_t *pe)
{
	gapTerminateLinkEvent_t *event = (gapTerminateLinkEvent_t *)pe;
	GAPRole_TerminateLink(pe->linkCmpl.connectionHandle);
	sec_bypass = 0;
	enable_advertising(adv_wanted);

	if(event->connectionHandle == conn_list.connHandle) {
		conn_list.connHandle = GAP_CONNHANDLE_INIT;
		conn_list.connInterval = 0;
		conn_list.connSlaveLatency = 0;
		conn_list.connTimeout = 0;
	} else {
		// Requested connection is not existed in connection list
	}
}

static void gap_onParamUpdate(uint16 connHandle, uint16 connInterval,
				uint16 connSlaveLatency, uint16 connTimeout)
{
	conn_list.connHandle = connHandle;
	conn_list.connInterval = connInterval;
	conn_list.connSlaveLatency = connSlaveLatency;
	conn_list.connTimeout = connTimeout;
}

static void gap_onStateChange(gapRole_States_t newState, gapRoleEvent_t *pEvent)
{
	switch(newState & GAPROLE_STATE_ADV_MASK) {
	case GAPROLE_ADVERTISING:
		if(pEvent->gap.opcode == GAP_LINK_TERMINATED_EVENT) {
			link_onTerminated(pEvent);
		}
		break;

	case GAPROLE_CONNECTED:
		if(pEvent->gap.opcode == GAP_LINK_ESTABLISHED_EVENT) {
			link_onEstablished(pEvent);
		}
		break;

	case GAPROLE_WAITING:
		if(pEvent->gap.opcode == GAP_LINK_TERMINATED_EVENT) {
			link_onTerminated(pEvent);
		} else if (adv_restart) {
			/* advertising has stopped: start it again with the new
			 * interval (only switched off for that, see link_apply()) */
			adv_restart = 0;
			enable_advertising(adv_wanted);
		}
		break;

	default:
		break;
	}
}

// GAP Role Callbacks
static gapRolesCBs_t gap_handlers = {
	gap_onStateChange,
	NULL,
	gap_onParamUpdate
};

// Broadcast Callbacks
static gapRolesBroadcasterCBs_t broadcast_handlers = {
	NULL,
	NULL
};

/* With IO caps "display only" the client types the PIN and we supply it.
 * The badge has no way to show a fresh one per pairing, so it is always the
 * one set over USB, like a Meshtastic node with a fixed PIN. */
static void bond_onPasscode(uint8 *addr, uint16 connHandle,
				uint8 uiInputs, uint8 uiOutputs)
{
	GAPBondMgr_PasscodeRsp(connHandle, SUCCESS, badge_cfg.ble_passkey);
}

static void reject_unauth_bond(uint16 connHandle);

static void bond_onPairState(uint16 connHandle, uint8 state, uint8 status)
{
	PRINT("ble: pair state %d status %02x\n", state, status);
	/* MITM protection is only what we ask for: a client can still pair
	 * "Just Works" without the PIN. ble_link_allowed() refuses such links,
	 * but the bond would take one of the few bond slots for nothing. */
	if (state == GAPBOND_PAIRING_STATE_BOND_SAVED
	    && !linkDB_State(connHandle, LINK_AUTHENTICATED))
		reject_unauth_bond(connHandle);
}

// GAP Bond Manager Callbacks
static gapBondCBs_t bond_managers = {
	bond_onPasscode,
	bond_onPairState,
	NULL
};


static void link_apply(int live);

static uint16 peripheral_task(uint8 task_id, uint16 events)
{
	if(events & SYS_EVENT_MSG) { // Handle BLE stack message
		uint8 *pMsg = tmos_msg_receive(taskid);
		if(pMsg) {
			processTMOSMsg((tmos_event_hdr_t *)pMsg);
			tmos_msg_deallocate(pMsg);
		}
		return (events ^ SYS_EVENT_MSG);
	}

	if(events & SBP_PARAM_UPDATE_EVT) {
		if(conn_list.connHandle != GAP_CONNHANDLE_INIT)
			GAPRole_PeripheralConnParamUpdateReq(conn_list.connHandle,
						badge_cfg.ble_link.conn_min,
						badge_cfg.ble_link.conn_max,
						badge_cfg.ble_link.conn_latency,
						badge_cfg.ble_link.conn_timeout,
						taskid);
		return (events ^ SBP_PARAM_UPDATE_EVT);
	}

	if(events & LINK_CHANGED_EVT) {
		link_apply(1);
		return (events ^ LINK_CHANGED_EVT);
	}

	return 0;
}

void ble_enable_advertise()
{
	uint8 e = TRUE;
	adv_wanted = TRUE;
	GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(uint8), &e);
}

void ble_disable_advertise()
{
	uint8 e = FALSE;
	adv_wanted = FALSE;
	GAPRole_SetParameter(GAPROLE_ADVERT_ENABLED, sizeof(uint8), &e);
}

/* Security on: the badge asks a client to pair as soon as it connects, with
 * the PIN as passkey (MITM protected), and keeps the bond, so each device
 * types the PIN once, like with a Meshtastic node. The profiles then refuse
 * writes from links that aren't paired (ble_link_allowed()).
 * Security off: nothing is asked for or needed, but a client that bonded
 * earlier can still encrypt with its bond instead of failing to reconnect.
 * Upstream had pairing switched off and a 4-digit code sent in clear text
 * that only guarded slot uploads. Takes effect for the next connection. */
void ble_apply_security()
{
	uint32 passkey = badge_cfg.ble_passkey;
	uint8 pairMode = badge_cfg.ble_security ? GAPBOND_PAIRING_MODE_INITIATE
	                                        : GAPBOND_PAIRING_MODE_WAIT_FOR_REQ;
	uint8 on = TRUE;
	uint8 sc = ble_sc_ok;
	uint8 ioCap = GAPBOND_IO_CAP_DISPLAY_ONLY;
	GAPBondMgr_SetParameter(GAPBOND_PERI_DEFAULT_PASSCODE, sizeof(uint32), &passkey);
	GAPBondMgr_SetParameter(GAPBOND_PERI_PAIRING_MODE, sizeof(uint8), &pairMode);
	GAPBondMgr_SetParameter(GAPBOND_PERI_MITM_PROTECTION, sizeof(uint8), &on);
	GAPBondMgr_SetParameter(GAPBOND_PERI_IO_CAPABILITIES, sizeof(uint8), &ioCap);
	GAPBondMgr_SetParameter(GAPBOND_PERI_BONDING_ENABLED, sizeof(uint8), &on);
	GAPBondMgr_SetParameter(GAPBOND_PERI_SC_PROTECTION, sizeof(uint8), &sc);
}

static void drop_link()
{
	if (conn_list.connHandle != GAP_CONNHANDLE_INIT)
		GAPRole_TerminateLink(conn_list.connHandle);
}

/* The USB commands below run in the USB ISR, where the BLE lib must not be
 * called, so they only flag the work for this task. */
static uint8 sec_taskid = INVALID_TASK_ID;
#define SEC_UPDATE_EVT 0x0001
static volatile uint8_t sec_forget;
static volatile uint8_t sec_changed;

/* address type + address of a peer whose bond has to go */
static uint8 unauth_peer[1 + B_ADDR_LEN];
static uint8_t unauth_pending;
static uint16 unauth_handle;

static void find_unauth_peer(linkDBItem_t *it)
{
	if (it->connectionHandle != unauth_handle)
		return;
	unauth_peer[0] = it->addrType;
	tmos_memcpy(&unauth_peer[1], it->addr, B_ADDR_LEN);
	unauth_pending = 1;
}

/* Erasing from inside the bond manager's own callback isn't safe, so
 * note the peer and let the task do it. */
static void reject_unauth_bond(uint16 connHandle)
{
	unauth_handle = connHandle;
	linkDB_PerformFunc(find_unauth_peer);
	tmos_set_event(sec_taskid, SEC_UPDATE_EVT);
}

static uint16 security_task(uint8 task_id, uint16 events)
{
	if (events & SEC_UPDATE_EVT) {
		if (unauth_pending) {
			unauth_pending = 0;
			GAPBondMgr_SetParameter(GAPBOND_ERASE_SINGLEBOND,
						sizeof(unauth_peer), unauth_peer);
			drop_link();
		}
		if (sec_forget) {
			sec_forget = 0;
			GAPBondMgr_SetParameter(GAPBOND_ERASE_ALLBONDS, 0, NULL);
			drop_link();
		}
		ble_apply_security();
		/* A client connected without pairing (or paired with the old PIN)
		 * has to pair again. */
		if (badge_cfg.ble_security)
			drop_link();
		if (sec_changed) {
			sec_changed = 0;
			bt_pairing_refresh();
		}
		return events ^ SEC_UPDATE_EVT;
	}
	return 0;
}

/* After ble_security or ble_passkey changed */
void ble_security_changed()
{
	sec_changed = 1;
	tmos_set_event(sec_taskid, SEC_UPDATE_EVT);
}

int ble_link_allowed(uint16_t connHandle)
{
	if (!badge_cfg.ble_security || sec_bypass)
		return 1;
	return linkDB_State(connHandle, LINK_ENCRYPTED)
	       && linkDB_State(connHandle, LINK_AUTHENTICATED);
}

void ble_security_bypass()
{
	sec_bypass = 1;
}

void ble_security_bypass_end()
{
	sec_bypass = 0;
}

/* Erases every bond and drops the current client */
void ble_forget_bonds()
{
	sec_forget = 1;
	tmos_set_event(sec_taskid, SEC_UPDATE_EVT);
}

uint8_t ble_bond_count()
{
	uint8 n = 0;
	GAPBondMgr_GetParameter(GAPBOND_BOND_COUNT, &n);
	return n;
}

// len should not exceed 20 chars excluding null-terminate char. Otherwise it
// will be trimmed off and return -1
static int setup_scan_rsp(char *name, uint8_t len)
{
	int ret = 0;
	// GAP - SCAN RSP data (max size = 31 bytes)
	uint8_t scanRspData[31] = {
		// connection interval range
		0x05, // length of this section
		GAP_ADTYPE_SLAVE_CONN_INTERVAL_RANGE,
		LO_UINT16(badge_cfg.ble_link.conn_min),
		HI_UINT16(badge_cfg.ble_link.conn_min),
		LO_UINT16(badge_cfg.ble_link.conn_max),
		HI_UINT16(badge_cfg.ble_link.conn_max),

		// Tx power level (upstream claimed 9 dBm, the radio was at 6)
		0x02, // length of this data
		GAP_ADTYPE_POWER_LEVEL,
		(uint8_t)badge_cfg.ble_link.tx_dbm,

		len + 1,
		GAP_ADTYPE_LOCAL_NAME_COMPLETE,
	};
	
	if (len < (31 - 11)) {
		tmos_memcpy(&scanRspData[11], name, len);
		ret = -1;
	} else {
		tmos_memcpy(&scanRspData[11], name, 20);
	}
	int total_len = 11 + len;
	tmos_memset(&scanRspData[total_len], 0, 31 - total_len);
	GAPRole_SetParameter(GAPROLE_SCAN_RSP_DATA, total_len, scanRspData);
	return ret;
}

static const int8_t tx_dbm[] = BLE_TX_LEVELS;
static const uint8_t tx_code[] = {
	LL_TX_POWEER_MINUS_16_DBM, LL_TX_POWEER_MINUS_12_DBM,
	LL_TX_POWEER_MINUS_8_DBM, LL_TX_POWEER_MINUS_5_DBM,
	LL_TX_POWEER_MINUS_3_DBM, LL_TX_POWEER_MINUS_1_DBM,
	LL_TX_POWEER_0_DBM, LL_TX_POWEER_1_DBM, LL_TX_POWEER_2_DBM,
	LL_TX_POWEER_3_DBM, LL_TX_POWEER_4_DBM, LL_TX_POWEER_5_DBM,
	LL_TX_POWEER_6_DBM,
};

/* The LL_TX_POWEER_* code for ble_tx_dbm */
uint8_t ble_tx_code()
{
	int8_t d = ble_tx_round(badge_cfg.ble_link.tx_dbm);
	for (unsigned i = 0; i < sizeof(tx_dbm); i++)
		if (tx_dbm[i] == d)
			return tx_code[i];
	return LL_TX_POWEER_6_DBM;
}

/* Hands badge_cfg's link settings to the stack. live = also to what is on
 * the air now: ask the client for the new connection parameters, restart
 * advertising with the new interval, switch the radio power.
 * The radio power only reaches new connections this way: the library copies
 * it into its advertising state once, when Bluetooth starts
 * (llAdvertiseCreateCore), and a restarted advertising keeps that copy. So
 * badgetool and the web panel save and restart the badge after a power
 * change. */
static void link_apply(int live)
{
	uint16_t min_interval = badge_cfg.ble_link.conn_min;
	uint16_t max_interval = badge_cfg.ble_link.conn_max;

	setup_scan_rsp(badge_cfg.ble_devname, 20);
	GAPRole_SetParameter(GAPROLE_MIN_CONN_INTERVAL, sizeof(uint16), &min_interval);
	GAPRole_SetParameter(GAPROLE_MAX_CONN_INTERVAL, sizeof(uint16), &max_interval);
	GAP_SetParamValue(TGAP_DISC_ADV_INT_MIN, badge_cfg.ble_link.adv_min);
	GAP_SetParamValue(TGAP_DISC_ADV_INT_MAX, badge_cfg.ble_link.adv_max);
	if (!live)
		return;

	LL_SetTxPowerLevel(ble_tx_code());
	if (conn_list.connHandle != GAP_CONNHANDLE_INIT) {
		tmos_set_event(taskid, SBP_PARAM_UPDATE_EVT);
	} else {
		uint8 on = FALSE;
		GAPRole_GetParameter(GAPROLE_ADVERT_ENABLED, &on);
		if (on) {
			adv_restart = 1;
			enable_advertising(FALSE);
		}
	}
}

/* After badge_cfg's link settings changed (from USB or BLE: the work
 * happens in the BLE task, see the USB note further down). */
void ble_link_changed()
{
	tmos_set_event(taskid, LINK_CHANGED_EVT);
}

/* What the client granted: interval (1.25 ms), latency, timeout (10 ms).
 * Returns 0 if nothing is connected. */
int ble_link_info(uint16_t *interval, uint16_t *latency, uint16_t *timeout)
{
	if (conn_list.connHandle == GAP_CONNHANDLE_INIT)
		return 0;
	*interval = conn_list.connInterval;
	*latency = conn_list.connSlaveLatency;
	*timeout = conn_list.connTimeout;
	return 1;
}

static void gap_init()
{
	GAPRole_PeripheralInit();

	// Set the GAP Role Parameters
	GAPRole_SetParameter(GAPROLE_ADVERT_DATA, sizeof(advertData), advertData);
	link_apply(0);

	// Set the GAP Characteristics
	GGS_SetParameter(GGS_DEVICE_NAME_ATT, 20,
				badge_cfg.ble_devname);

	ble_apply_security();

	GAPRole_BroadcasterSetCB(&broadcast_handlers);

	GGS_AddService(GATT_ALL_SERVICES);
	GATTServApp_AddService(GATT_ALL_SERVICES);
}

void peripheral_init()
{
	taskid = TMOS_ProcessEventRegister(peripheral_task);
	sec_taskid = TMOS_ProcessEventRegister(security_task);

	initConn(&conn_list);
	gap_init();

	GAPRole_PeripheralStartDevice(taskid, &bond_managers, &gap_handlers);
}
