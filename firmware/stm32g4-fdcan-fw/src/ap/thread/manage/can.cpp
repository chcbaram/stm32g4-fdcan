#include "can.h"

#include "thread.h"
#include "mode.h"
#include "common/event.h"
#include "cmd/cmd_thread.h"


#define RX2_BATCH_MAX       480       // RX2 묶음 DATA 최대 (USB 송신 큐 1 KB 에 둘이 들어가게)
#define RX2_BATCH_US        1000      // 첫 레코드를 넣은 뒤 이만큼 지나면 보낸다
#define PERIODIC_SLOTS      8         // 보드 주기 송신 슬롯 (B1)
#define PERIODIC_MIN_US     100


// 보드 주기 송신 슬롯 하나. TIM2 µs 시계로 때가 되면 송신 FIFO 에 넣는다
typedef struct
{
  bool      active;
  bool      report;     // 스스로 멈췄다 → 바로 알린다
  uint32_t  period_us;
  uint32_t  count;      // 0 = 멈출 때까지
  uint32_t  sent;       // 실제로 나간 수 (송신 확인이 없으면 넣은 수)
  uint32_t  queued;     // 송신 FIFO 에 넣은 수 (count 와 견준다)
  uint32_t  next_us;
  can_msg_t msg;
} periodic_t;


static bool canThreadinit(void);
static bool canThreadupdate(void);
static bool canCmdOpen(cmd_t *p_cmd);
static bool canCmdClose(cmd_t *p_cmd);
static bool canCmdData(cmd_t *p_cmd);
static bool canCmdSetFilter(cmd_t *p_cmd);
static bool canCmdGetFilter(cmd_t *p_cmd);
static bool canCmdBusStatus(cmd_t *p_cmd);
static void canBusStatusUpdate(void);
static void canRx1Update(void);
static void canRx2Update(void);
static void canStatUpdate(void);
static bool canCmdPeriodicSet(cmd_t *p_cmd);
static bool canCmdPeriodicStop(cmd_t *p_cmd);
static bool canCmdTimingSet(cmd_t *p_cmd);
static bool canCmdTimingGet(cmd_t *p_cmd);
static bool canCmdTimingConst(cmd_t *p_cmd);
static void canPeriodicUpdate(void);
static void canPeriodicClear(void);
static void rx2Flush(void);
static void rx2Append(uint32_t t_us, const can_msg_t *msg);
static void rx2AppendErr(const can_err_rec_t *e);

#ifdef _USE_HW_CLI
static void cliCmd(cli_args_t *args);
#endif

static bool is_enable = false;
static bool is_open = false;
static bool is_tx_update = false;
static bool is_rx_update = false;
static uint8_t can_ch = _DEF_CAN1;
static CanFilterType_t can_filter_type    = CAN_ID_MASK;
static CanIdType_t     can_filter_id_type = CAN_STD;
static uint32_t        can_filter_id1     = 0x00000000;
static uint32_t        can_filter_id2     = 0x00000000;

// RX2 (정밀 수신): 받은 프레임을 µs 시각 레코드로 묶어 CAN_RX 로 보낸다. CAN_STAT 은 1 초마다.
static bool     rx2 = false;
static uint8_t  rx2_buf[RX2_BATCH_MAX];
static uint32_t rx2_len = 0;
static uint32_t rx2_n   = 0;
static uint32_t rx2_t0  = 0;
static uint32_t lost_usb = 0;
static uint32_t stat_ms = 0;
static uint32_t stat_lost = 0;
// 오류 레코드와 시각 순서로 섞으려고 꺼내 둔 프레임 하나
static can_msg_t rx2_pend;
static bool      rx2_pend_valid = false;

// 보드 주기 송신 슬롯 (B1)
static periodic_t periodic[PERIODIC_SLOTS];
static uint32_t   periodic_stat_ms = 0;

// 비트 타이밍 (8.5): CAN_TIMING_SET 으로 맡아 둔 것. 열 때 옵션 bit3 이면 쓴다
static bool         timing_valid = false;
static can_timing_t timing_set;

// 버스 상태 EVENT: 마지막으로 PC 에 보낸 것
static bool             bus_sent_valid = false;
static can_bus_status_t bus_sent;
static uint32_t         bus_sent_time  = 0;

__attribute__((section(".thread"))) 
static volatile thread_t thread_obj = 
  {
    .name = "can",
    .is_enable = true,
    .init = canThreadinit,
    .update = canThreadupdate
  };

__attribute__((section(".cmd_process"))) 
static volatile cmd_process_t cmd_obj[] = 
  {
    {PKT_TYPE_CMD,  "CMD_CAN_OPEN",       CMD_CAN_OPEN,       canCmdOpen},
    {PKT_TYPE_CMD,  "CMD_CAN_CLOSE",      CMD_CAN_CLOSE,      canCmdClose},
    {PKT_TYPE_CMD,  "CMD_CAN_SET_FILTER", CMD_CAN_SET_FILTER, canCmdSetFilter},
    {PKT_TYPE_CMD,  "CMD_CAN_GET_FILTER", CMD_CAN_GET_FILTER, canCmdGetFilter},
    {PKT_TYPE_CMD,  "CMD_CAN_ERR_INFO",   CMD_CAN_ERR_INFO,   canCmdBusStatus},
    {PKT_TYPE_CMD,  "CMD_CAN_PERIODIC_SET",  CMD_CAN_PERIODIC_SET,  canCmdPeriodicSet},
    {PKT_TYPE_CMD,  "CMD_CAN_PERIODIC_STOP", CMD_CAN_PERIODIC_STOP, canCmdPeriodicStop},
    {PKT_TYPE_CMD,  "CMD_CAN_TIMING_SET",  CMD_CAN_TIMING_SET,  canCmdTimingSet},
    {PKT_TYPE_CMD,  "CMD_CAN_TIMING_GET",  CMD_CAN_TIMING_GET,  canCmdTimingGet},
    {PKT_TYPE_CMD,  "CMD_CAN_TIMING_CONST", CMD_CAN_TIMING_CONST, canCmdTimingConst},
    {PKT_TYPE_CAN,  "CMD_CAN_DATA",       CMD_CAN_DATA,       canCmdData}
  };


bool canThreadinit(void)
{
  (void)thread_obj;

#ifdef _USE_HW_CLI
  cliAdd("canbus", cliCmd);
#endif 
  return true;
}

bool canThreadupdate(void)
{
  if (modeObj()->getMode() == MODE_USB_TO_CLI && modeObj()->getType() == TYPE_USB_UART)
    is_enable = false;
  else
    is_enable = true;

  if (is_enable == true)
  {
    canUpdate();

    if (is_open == true)
    {
      canBusStatusUpdate();
    }

    if (is_open == true)
    {
      canPeriodicUpdate();
      if (rx2 == true)
      {
        canRx2Update();
        canStatUpdate();
      }
      else
      {
        canRx1Update();
      }
    }
  }
  // USB 가 끊기면(DTR 꺼짐) 버스도 닫는다
  if (is_open == true && usbIsOpen() == false)
  {
    canClose(can_ch);
    canPeriodicClear();
    is_open = false;
    logPrintf("[  ] canCmdClose()\n");
  }
  return true;
}

// 예전 형식: 프레임 하나에 CAN_DATA 패킷 하나 (ms 16 비트)
void canRx1Update(void)
{
  if (canMsgAvailable(can_ch))
  {
      can_msg_t msg;
      uint8_t buf[256];
      data_t stamp;
      uint8_t index;

      canMsgRead(can_ch, &msg);

      is_rx_update = true;
      stamp.u32D = millis();

      index = 0;
      buf[index++] = stamp.u8Data[0];
      buf[index++] = stamp.u8Data[1];
      buf[index++] = (uint8_t)msg.frame;
      buf[index++] = (uint8_t)msg.id_type;
      buf[index++] = (uint8_t)msg.dlc;
      buf[index++] = (uint8_t)(msg.id >> 0);
      buf[index++] = (uint8_t)(msg.id >> 8);
      buf[index++] = (uint8_t)(msg.id >> 16);
      buf[index++] = (uint8_t)(msg.id >> 24);
      buf[index++] = (uint8_t)(msg.length);
      for (int i=0; i<msg.length; i++)
        buf[index++] = msg.data[i];

      // 패킷을 통째로 넣을 자리가 있을 때만 (PC 가 늦게 읽으면 기다리지 않고 버린다: F10)
      if (cdcTxFree() >= (uint32_t)index + 10)
        cmdObj()->sendPacket(PKT_TYPE_CAN, CMD_CAN_DATA, OK, buf, index);
      else
        lost_usb++;
    }
}

static void rx2Flush(void)
{
  if (rx2_len == 0) return;

  if (cdcTxFree() >= rx2_len + 10)
    cmdObj()->sendPacket(PKT_TYPE_CAN, CMD_CAN_RX, OK, rx2_buf, rx2_len);
  else
    lost_usb += rx2_n;
  rx2_len = 0;
  rx2_n   = 0;
}

// 레코드 하나를 묶음에 넣는다: t_us u32, id u32, flags u8, dlc u8, data.
// 보낸 것(tx_tag)이면 flags bit4, 주기 송신 슬롯이 보낸 것이면 bit6 과 id 의 bit 29..31 에 슬롯 번호 (8.4)
static void rx2Append(uint32_t t_us, const can_msg_t *msg)
{
  uint32_t size = 10 + msg->length;
  if (rx2_len + size > RX2_BATCH_MAX)
  {
    rx2Flush();
  }
  if (rx2_len == 0)
  {
    rx2_t0 = canMicros();
  }
  uint8_t *p = &rx2_buf[rx2_len];
  uint8_t flags = 0;
  if (msg->id_type == CAN_EXT)      flags |= 0x01;
  if (msg->frame != CAN_CLASSIC)    flags |= 0x02;
  if (msg->frame == CAN_FD_BRS)     flags |= 0x04;
  uint32_t id = msg->id;
  if (msg->tx_tag != 0)             flags |= 0x10;
  if (msg->tx_tag >= 2)
  {
    flags |= 0x40;
    id    |= (uint32_t)(msg->tx_tag - 2) << 29;
  }
  memcpy(&p[0], &t_us, 4);
  memcpy(&p[4], &id, 4);
  p[8] = flags;
  p[9] = (uint8_t)msg->dlc;
  memcpy(&p[10], msg->data, msg->length);
  rx2_len += size;
  rx2_n++;
}

// 오류 레코드 (8.3): t_us, 종류 · 구간 · TEC · REC, flags 0x20, dlc 0
static void rx2AppendErr(const can_err_rec_t *e)
{
  if (rx2_len + 10 > RX2_BATCH_MAX)
  {
    rx2Flush();
  }
  if (rx2_len == 0)
  {
    rx2_t0 = canMicros();
  }
  uint8_t *p = &rx2_buf[rx2_len];
  memcpy(&p[0], &e->t_us, 4);
  p[4] = e->lec;
  p[5] = e->phase;
  p[6] = e->tec;
  p[7] = e->rec;
  p[8] = 0x20;
  p[9] = 0;
  rx2_len += 10;
  rx2_n++;
}

// 받은 프레임과 오류를 시각 순서대로 섞어 레코드로 묶는다
void canRx2Update(void)
{
  while (true)
  {
    if (rx2_pend_valid != true && canMsgAvailable(can_ch))
    {
      canMsgRead(can_ch, &rx2_pend);
      rx2_pend_valid = true;
    }
    can_err_rec_t er;
    bool has_err = canErrRecPeek(can_ch, &er);
    if (rx2_pend_valid != true && has_err != true)
      break;

    if (has_err && (rx2_pend_valid != true || (int32_t)(er.t_us - rx2_pend.time_us) <= 0))
    {
      canErrRecRead(can_ch, &er);
      rx2AppendErr(&er);
    }
    else
    {
      rx2Append(rx2_pend.time_us, &rx2_pend);
      // 슬롯이 보낸 것이 실제로 나갔으면 그 슬롯의 보낸 수
      if (rx2_pend.tx_tag >= 2 && rx2_pend.tx_tag - 2 < PERIODIC_SLOTS)
        periodic[rx2_pend.tx_tag - 2].sent++;
      rx2_pend_valid = false;
      is_rx_update = true;
    }
  }

  if (rx2_len > 0 && canMicros() - rx2_t0 >= RX2_BATCH_US)
  {
    rx2Flush();
  }
}

void canPeriodicClear(void)
{
  memset(periodic, 0, sizeof(periodic));
}

// CAN_PERIODIC_SET: slot u8, 0 u8, period_us u32, count u32, id u32, flags u8, dlc u8, data
bool canCmdPeriodicSet(cmd_t *p_cmd)
{
  uint8_t *d = p_cmd->packet.data;
  uint32_t len = p_cmd->packet.length;

  if (is_open != true)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_NOT_OPEN, NULL, 0);
    return true;
  }
  if (len < 16)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }
  uint8_t slot = d[0];
  if (slot >= PERIODIC_SLOTS)
  {
    cmdObj()->sendResp(p_cmd, ERR_INVAILD_INDEX, NULL, 0);
    return true;
  }
  uint32_t period, count, id;
  memcpy(&period, &d[2], 4);
  memcpy(&count,  &d[6], 4);
  memcpy(&id,     &d[10], 4);
  uint8_t flags = d[14];
  uint8_t dlc   = d[15];

  CanFrame_t  frame   = (flags & 0x02) ? ((flags & 0x04) ? CAN_FD_BRS : CAN_FD_NO_BRS) : CAN_CLASSIC;
  CanIdType_t id_type = (flags & 0x01) ? CAN_EXT : CAN_STD;
  can_msg_t msg;
  if (period < PERIODIC_MIN_US || dlc > CAN_DLC_64 || (frame == CAN_CLASSIC && dlc > CAN_DLC_8) ||
      canMsgInit(&msg, frame, id_type, (CanDlc_t)dlc) != true || len < 16U + msg.length)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }
  msg.id = id & ((id_type == CAN_STD) ? 0x7FF : 0x1FFFFFFF);
  msg.tx_tag = (uint8_t)(2 + slot);
  memcpy(msg.data, &d[16], msg.length);

  periodic_t *s = &periodic[slot];
  bool restart = (s->active != true) || (s->period_us != period);
  s->msg       = msg;
  s->count     = count;
  s->period_us = period;
  if (restart)
  {
    // 새로 시작하거나 주기가 바뀌면 지금부터 센다 (데이터만 바뀌면 순서를 이어 간다)
    s->sent    = 0;
    s->queued  = 0;
    s->next_us = canMicros();
    s->active  = true;
  }
  s->report = false;

  cmdObj()->sendResp(p_cmd, OK, NULL, 0);
  return true;
}

// CAN_PERIODIC_STOP: slot u8 (0xFF = 모두)
bool canCmdPeriodicStop(cmd_t *p_cmd)
{
  uint8_t slot = p_cmd->packet.length >= 1 ? p_cmd->packet.data[0] : 0xFF;

  if (slot == 0xFF)
  {
    for (int i=0; i<PERIODIC_SLOTS; i++) periodic[i].active = false;
  }
  else if (slot < PERIODIC_SLOTS)
  {
    periodic[slot].active = false;
  }
  else
  {
    cmdObj()->sendResp(p_cmd, ERR_INVAILD_INDEX, NULL, 0);
    return true;
  }

  // 남은 슬롯이 없으면 하드웨어에 남은 송신(ACK 가 없어 계속 다시 보내는 것)도 취소한다
  bool any = false;
  for (int i=0; i<PERIODIC_SLOTS; i++) any |= periodic[i].active;
  if (any != true) canTxAbort(can_ch);

  cmdObj()->sendResp(p_cmd, OK, NULL, 0);
  return true;
}

// 때가 된 슬롯을 보낸다. 밀렸으면 몰아서 보내지 않고 다음 주기부터. 슬롯 상태는 1 초마다 · 멈추면 바로 알린다
void canPeriodicUpdate(void)
{
  uint32_t now = canMicros();
  bool any = false;
  bool report = false;

  for (int i=0; i<PERIODIC_SLOTS; i++)
  {
    periodic_t *s = &periodic[i];
    if (s->active != true)
    {
      report |= s->report;
      continue;
    }
    any = true;
    if ((int32_t)(now - s->next_us) < 0)
      continue;

    // 못 넣으면 드라이버가 tx_drop 으로 센다. 송신 확인(RX2)이면 나간 수는 TX 이벤트로 센다
    if (canMsgWrite(can_ch, &s->msg, 0) == true)
    {
      s->queued++;
      if (rx2 != true)
        s->sent++;
    }
    s->next_us += s->period_us;
    if ((int32_t)(now - s->next_us) >= 0)
    {
      s->next_us = now + s->period_us;
    }
    if (s->count != 0 && s->queued >= s->count)
    {
      s->active = false;
      s->report = true;
      report = true;
    }
  }

  uint32_t now_ms = millis();
  if (report || (any && now_ms - periodic_stat_ms >= 1000))
  {
    uint8_t buf[PERIODIC_SLOTS * 6];
    uint32_t n = 0;
    for (int i=0; i<PERIODIC_SLOTS; i++)
    {
      periodic_t *s = &periodic[i];
      if (s->active || s->report)
      {
        buf[n++] = (uint8_t)i;
        buf[n++] = s->active ? 1 : 0;
        memcpy(&buf[n], &s->sent, 4);
        n += 4;
        s->report = false;
      }
    }
    if (n > 0 && cdcTxFree() >= n + 10)
    {
      cmdObj()->sendPacket(PKT_TYPE_EVENT, CMD_CAN_PERIODIC_STAT, OK, buf, n);
    }
    periodic_stat_ms = now_ms;
  }
}

// 1 초마다, 그리고 놓친 수가 늘면 바로 (100 ms 에 한 번까지)
void canStatUpdate(void)
{
  can_counters_t cnt;
  uint8_t buf[32];
  uint32_t now_ms = millis();

  canGetCounters(can_ch, &cnt);
  uint32_t lost = cnt.lost_hw + cnt.lost_queue + lost_usb;
  bool due = (now_ms - stat_ms >= 1000) || (lost != stat_lost && now_ms - stat_ms >= 100);
  if (due != true)
    return;

  uint32_t t = canMicros();
  memcpy(&buf[0],  &t, 4);
  memcpy(&buf[4],  &cnt.rx, 4);
  memcpy(&buf[8],  &cnt.tx, 4);
  memcpy(&buf[12], &cnt.lost_hw, 4);
  memcpy(&buf[16], &cnt.lost_queue, 4);
  memcpy(&buf[20], &lost_usb, 4);
  memcpy(&buf[24], &cnt.tx_drop, 4);
  uint32_t err_dropped = canErrRecDropped(can_ch);
  memcpy(&buf[28], &err_dropped, 4);
  if (cdcTxFree() >= sizeof(buf) + 10)
  {
    cmdObj()->sendPacket(PKT_TYPE_EVENT, CMD_CAN_STAT, OK, buf, sizeof(buf));
  }
  stat_ms   = now_ms;
  stat_lost = lost;
}

bool canCmdOpen(cmd_t *p_cmd)
{
  CanMode_t mode;
  CanFrame_t frame;
  CanBaud_t baud;
  CanBaud_t baud_data;
  uint8_t   flags = 0;

  if (p_cmd->packet.length < 4)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }

  mode      = (CanMode_t) p_cmd->packet.data[0];
  frame     = (CanFrame_t)p_cmd->packet.data[1];
  baud      = (CanBaud_t) p_cmd->packet.data[2];
  baud_data = (CanBaud_t) p_cmd->packet.data[3];
  // 판 2: 다섯째 바이트 = 옵션 (bit0 자동 재전송, bit1 bus-off 수동 복구). 없으면 예전 동작.
  if (p_cmd->packet.length >= 5)
  {
    flags = p_cmd->packet.data[4];
  }

  logPrintf("[  ] canCmdOpen()\n");
  logPrintf("     mode      : %d\n", mode);
  logPrintf("     frame     : %d\n", frame);
  logPrintf("     baud      : %d\n", baud);
  logPrintf("     baud_data : %d\n", baud_data);
  logPrintf("     flags     : 0x%X\n", flags);

  if (canIsOpen(can_ch) == true)
  {
    canClose(can_ch);
  }
  is_open = false;

  if ((uint32_t)mode > CAN_LOOPBACK || (uint32_t)frame > CAN_FD_BRS ||
      (uint32_t)baud > CAN_1M || (uint32_t)baud_data > CAN_5M)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }

  // bit3: 맡아 둔 비트 타이밍으로 (없으면 거절)
  if ((flags & 0x08) && timing_valid != true)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }
  canSetTiming(can_ch, (flags & 0x08) ? &timing_set : NULL);

  canSetOption(can_ch, (flags & 0x01) != 0, (flags & 0x02) == 0);
  // bit2: 정밀 수신 (CAN_RX · CAN_STAT)
  rx2      = (flags & 0x04) != 0;
  // 송신 확인은 RX2 와 함께: 나간 프레임을 TX 레코드로 (8.4)
  canSetTxConfirm(can_ch, rx2);
  rx2_len  = 0;
  rx2_n    = 0;
  rx2_pend_valid = false;
  lost_usb = 0;
  stat_ms  = millis() - 1000;   // 열면 바로 한 번
  stat_lost = 0;
  canPeriodicClear();
  is_open = canOpen(can_ch, mode, frame, baud, baud_data);
  logPrintf("     is_open   : %s\n", is_open ? "True":"False");

  // 열면 필터는 모두 받기로 (지난 연결의 필터를 다시 걸지 않는다). PC 가 필요하면 연 뒤에 보낸다.
  can_filter_type    = CAN_ID_MASK;
  can_filter_id_type = CAN_STD;
  can_filter_id1     = 0;
  can_filter_id2     = 0;
  bus_sent_valid     = false;

  cmdObj()->sendResp(p_cmd, is_open ? OK : ERR_CAN_NOT_OPEN, NULL, 0);
  return true;
}

// 타이밍 레코드 16 B: n_brp u16, n_seg1 u16, n_seg2, n_sjw, d_brp, d_seg1, d_seg2, d_sjw, tdc_mode, tdc_offset, tdc_filter, 0 0 0
static void timingPut(uint8_t *b, const can_timing_t *t)
{
  memset(b, 0, 16);
  memcpy(&b[0], &t->n_brp, 2);
  memcpy(&b[2], &t->n_seg1, 2);
  b[4]  = t->n_seg2;
  b[5]  = t->n_sjw;
  b[6]  = t->d_brp;
  b[7]  = t->d_seg1;
  b[8]  = t->d_seg2;
  b[9]  = t->d_sjw;
  b[10] = t->tdc_mode;
  b[11] = t->tdc_offset;
  b[12] = t->tdc_filter;
}

// CAN_TIMING_SET: 레코드를 검사해 맡아 둔다 (다음 CAN_OPEN 옵션 bit3). 응답은 맡은 값 그대로
bool canCmdTimingSet(cmd_t *p_cmd)
{
  uint8_t *d = p_cmd->packet.data;
  can_timing_t t;

  if (p_cmd->packet.length < 13)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }
  memcpy(&t.n_brp, &d[0], 2);
  memcpy(&t.n_seg1, &d[2], 2);
  t.n_seg2     = d[4];
  t.n_sjw      = d[5];
  t.d_brp      = d[6];
  t.d_seg1     = d[7];
  t.d_seg2     = d[8];
  t.d_sjw      = d[9];
  t.tdc_mode   = d[10];
  t.tdc_offset = d[11];
  t.tdc_filter = d[12];

  // 범위 검사는 드라이버가 (지금 열린 버스에는 영향 없음: 열 때 bit3 이 없으면 다시 표로 돌린다)
  if (canSetTiming(can_ch, &t) != true)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }
  canSetTiming(can_ch, NULL);
  timing_set   = t;
  timing_valid = true;

  uint8_t buf[16];
  timingPut(buf, &t);
  cmdObj()->sendResp(p_cmd, OK, buf, sizeof(buf));
  return true;
}

// CAN_TIMING_GET: 지금 들어간 값 (레지스터)
bool canCmdTimingGet(cmd_t *p_cmd)
{
  can_timing_t t;

  if (is_open != true || canGetTiming(can_ch, &t) != true)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_NOT_OPEN, NULL, 0);
    return true;
  }
  uint8_t buf[16];
  timingPut(buf, &t);
  cmdObj()->sendResp(p_cmd, OK, buf, sizeof(buf));
  return true;
}

// CAN_TIMING_CONST (48 B): clock u32, nominal 8 개 · data 8 개 (u16: tseg1 min · max, tseg2 min · max, sjw max,
// brp min · max · inc), TDC 6 개 (u16: offset min · max, filter min · max, 0, 0). STM32G4 FDCAN 값
bool canCmdTimingConst(cmd_t *p_cmd)
{
  static const uint16_t c[22] =
    {
      2, 256, 2, 128, 128, 1, 512, 1,   // nominal
      1,  32, 1,  16,  16, 1,  32, 1,   // data
      0, 127, 0, 127,   0, 0            // TDC
    };
  uint8_t buf[4 + sizeof(c)];
  uint32_t clock = HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_FDCAN);   // DEV_INFO.can_clock 과 같음

  memcpy(&buf[0], &clock, 4);
  memcpy(&buf[4], c, sizeof(c));
  cmdObj()->sendResp(p_cmd, OK, buf, sizeof(buf));
  return true;
}

bool canCmdClose(cmd_t *p_cmd)
{
  logPrintf("[  ] canCmdClose()\n");
  canClose(can_ch);
  canPeriodicClear();
  is_open = false;

  cmdObj()->sendResp(p_cmd, OK, NULL, 0);
  return true;
}

bool canCmdData(cmd_t *p_cmd)
{
  can_msg_t msg;

  if (is_open != true)
    return false;


  // USB -> CAN
  //
  is_tx_update = true;

  
  CanFrame_t  frame;
  CanIdType_t id_type;
  CanDlc_t    dlc;
  data_t      id;
  data_t      timestamp;
  uint8_t     length;
    
  (void)timestamp;

  // 값 확인: 헤더 10 B + 데이터가 패킷에 다 있어야 한다 (예전에는 dlc 가 15 를 넘으면 스택을 넘쳐 썼다)
  if (p_cmd->packet.length < 10)
    return true;

  timestamp.u8Data[0] = p_cmd->packet.data[0];
  timestamp.u8Data[1] = p_cmd->packet.data[1];

  frame   = (CanFrame_t )p_cmd->packet.data[2];
  id_type = (CanIdType_t)p_cmd->packet.data[3];
  dlc     = (CanDlc_t   )p_cmd->packet.data[4];
  
  id.u8Data[0] = p_cmd->packet.data[5];
  id.u8Data[1] = p_cmd->packet.data[6];
  id.u8Data[2] = p_cmd->packet.data[7];
  id.u8Data[3] = p_cmd->packet.data[8];

  length = p_cmd->packet.data[9];

  if ((uint32_t)frame > CAN_FD_BRS || (uint32_t)id_type > CAN_EXT || (uint32_t)dlc > CAN_DLC_64)
    return true;
  if (frame == CAN_CLASSIC && dlc > CAN_DLC_8)
    return true;
  if (canMsgInit(&msg, frame, id_type, dlc) != true)
    return true;
  if (length != msg.length || p_cmd->packet.length < 10 + msg.length)
    return true;

  for (int i=0; i<msg.length; i++)
    msg.data[i] = p_cmd->packet.data[10+i];

  msg.id = id.u32D;
  msg.tx_tag = 1;

  // logPrintf("id    0x%X\n", msg.id);
  // logPrintf("frame   %d\n", msg.frame);
  // logPrintf("id_type %d\n", msg.id_type);
  // logPrintf("dlc     %d\n", msg.dlc);

  // 버스가 PASSIVE · BUS-OFF 면(ACK 없음 등) 송신 FIFO 가 비지 않으므로 기다리지 않고 버린다.
  // 기다리면 그동안 USB 를 읽지 못해 PC 의 쓰기가 막힌다. 정상일 때만 잠깐(2 ms) 자리를 기다린다.
  uint32_t tx_wait = (canGetError(can_ch) & (CAN_ERR_PASSIVE | CAN_ERR_BUS_OFF)) ? 0 : 2;
  canMsgWrite(can_ch, &msg, tx_wait);

  return true;
}

bool canCmdSetFilter(cmd_t *p_cmd)
{
  if (is_open != true)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_NOT_OPEN, NULL, 0);
    return true;
  }
  if (p_cmd->packet.length < 10 || p_cmd->packet.data[0] > CAN_ID_RANGE || p_cmd->packet.data[1] > CAN_EXT)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_BAD_PARAM, NULL, 0);
    return true;
  }

  can_filter_type    = (CanFilterType_t)p_cmd->packet.data[0];
  can_filter_id_type = (CanIdType_t)p_cmd->packet.data[1];

  memcpy(&can_filter_id1, &p_cmd->packet.data[2], 4);
  memcpy(&can_filter_id2, &p_cmd->packet.data[6], 4);

  // logPrintf("type    : %d\n", can_filter_type);
  // logPrintf("id_type : %d\n", can_filter_id_type);
  // logPrintf("id1     : 0x%X\n", can_filter_id1);
  // logPrintf("id2     : 0x%X\n", can_filter_id2);
  
  canSetFilterType(can_filter_type);
  canConfigFilter(can_ch, 0, can_filter_id_type, can_filter_id1, can_filter_id2);

  cmdObj()->sendResp(p_cmd, OK, NULL, 0);
  return true;    
}

bool canCmdGetFilter(cmd_t *p_cmd)
{
  uint8_t buf[64];

  if (is_open != true)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_NOT_OPEN, NULL, 0);
    return true;
  }

  buf[0] = (uint8_t)can_filter_type;
  buf[1] = (uint8_t)can_filter_id_type;

  memcpy(&buf[2], &can_filter_id1, 4);
  memcpy(&buf[6], &can_filter_id2, 4);

  cmdObj()->sendResp(p_cmd, OK, buf, 10);
  return true;    
}

// 버스 상태 16 B (PC 프로토콜 0x0113): state, lec, dlec, 0, tec u16, rec u16, bus_off u32, errors u32
static uint32_t busStatusEncode(const can_bus_status_t *p, uint8_t *buf)
{
  buf[0] = p->state;
  buf[1] = p->lec;
  buf[2] = p->dlec;
  buf[3] = 0;
  memcpy(&buf[4],  &p->tec, 2);
  memcpy(&buf[6],  &p->rec, 2);
  memcpy(&buf[8],  &p->bus_off, 4);
  memcpy(&buf[12], &p->errors, 4);
  return 16;
}

bool canCmdBusStatus(cmd_t *p_cmd)
{
  can_bus_status_t st;
  uint8_t buf[16];

  if (is_open != true || canGetBusStatus(can_ch, &st) != true)
  {
    cmdObj()->sendResp(p_cmd, ERR_CAN_NOT_OPEN, NULL, 0);
    return true;
  }
  cmdObj()->sendResp(p_cmd, OK, buf, busStatusEncode(&st, buf));
  return true;
}

// 버스 상태가 바뀌면 EVENT 로 알린다: 연 뒤 처음 한 번, 상태가 바뀌면 바로, 카운터만 바뀌면 100 ms 에 한 번까지.
// bus-off 자동 복구는 몇 ms 만에 끝나 상태로는 못 볼 수 있으므로, bus-off 횟수가 늘면 BUS-OFF 를 한 번 보낸다.
void canBusStatusUpdate(void)
{
  can_bus_status_t st;
  uint8_t buf[16];
  bool send = false;

  memset(&st, 0, sizeof(st));   // 채움 바이트까지 0 (memcmp 로 비교한다)
  if (canGetBusStatus(can_ch, &st) != true)
    return;

  if (bus_sent_valid != true)
  {
    send = true;
  }
  else if (st.bus_off != bus_sent.bus_off && st.state != CAN_BUS_OFF)
  {
    can_bus_status_t off = st;
    off.state = CAN_BUS_OFF;
    cmdObj()->sendPacket(PKT_TYPE_EVENT, CMD_CAN_ERR_INFO, OK, buf, busStatusEncode(&off, buf));
    send = true;
  }
  else if (st.state != bus_sent.state)
  {
    send = true;
  }
  else if (memcmp(&st, &bus_sent, sizeof(st)) != 0 && millis() - bus_sent_time >= 100)
  {
    send = true;
  }

  if (send == true)
  {
    cmdObj()->sendPacket(PKT_TYPE_EVENT, CMD_CAN_ERR_INFO, OK, buf, busStatusEncode(&st, buf));
    bus_sent       = st;
    bus_sent_valid = true;
    bus_sent_time  = millis();
  }
}

static bool getTxUpdate(void)
{
  bool ret;

  ret = is_tx_update;
  is_tx_update = false;

  return ret;
}

static bool getRxUpdate(void)
{
  bool ret;

  ret = is_rx_update;
  is_rx_update = false;

  return ret;
}

can_obj_t *canObj(void)
{
  static can_obj_t obj = 
  {
    .getTxUpdate = getTxUpdate,
    .getRxUpdate = getRxUpdate
  };

  return &obj;
}

#ifdef _USE_HW_CLI
void cliCmd(cli_args_t *args)
{
  bool ret = false;


  if (args->argc == 1 && args->isStr(0, "info"))
  {
    cliPrintf("enable  : %s\n", is_enable ? "True":"False");
    cliPrintf("is_open : %s\n", is_open ? "True":"False");
    ret = true;
  }

  if (ret == false)
  {
    cliPrintf("canbus info\n");
  }
}
#endif
