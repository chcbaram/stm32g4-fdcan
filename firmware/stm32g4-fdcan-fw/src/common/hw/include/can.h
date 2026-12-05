#ifndef CAN_H_
#define CAN_H_

#ifdef __cplusplus
 extern "C" {
#endif

#include "hw_def.h"


#ifdef _USE_HW_CAN


#define CAN_MAX_CH            HW_CAN_MAX_CH
#define CAN_MSG_RX_BUF_MAX    HW_CAN_MSG_RX_BUF_MAX


typedef enum
{
  CAN_100K,
  CAN_125K,
  CAN_250K,
  CAN_500K,
  CAN_1M,
  CAN_2M,
  CAN_4M,
  CAN_5M,
} CanBaud_t;

typedef enum
{
  CAN_NORMAL,
  CAN_MONITOR,
  CAN_LOOPBACK,
} CanMode_t;

typedef enum
{
  CAN_CLASSIC,
  CAN_FD_NO_BRS,
  CAN_FD_BRS,
} CanFrame_t;

typedef enum
{
  CAN_STD,
  CAN_EXT
} CanIdType_t;

typedef enum
{
  CAN_DLC_0,
  CAN_DLC_1,
  CAN_DLC_2,
  CAN_DLC_3,
  CAN_DLC_4,
  CAN_DLC_5,
  CAN_DLC_6,
  CAN_DLC_7,
  CAN_DLC_8,
  CAN_DLC_12,
  CAN_DLC_16,
  CAN_DLC_20,
  CAN_DLC_24,
  CAN_DLC_32,
  CAN_DLC_48,
  CAN_DLC_64
} CanDlc_t;

typedef enum
{
  CAN_ID_MASK,
  CAN_ID_RANGE
} CanFilterType_t;

typedef enum
{
  CAN_ERR_NONE      = 0x00000000,
  CAN_ERR_PASSIVE   = 0x00000001,
  CAN_ERR_WARNING   = 0x00000002,
  CAN_ERR_BUS_OFF   = 0x00000004,
  CAN_ERR_BUS_FAULT = 0x00000008,
  CAN_ERR_ETC       = 0x00000010,
} CanErr_t;

typedef enum
{
  CAN_EVT_NONE,
  CAN_EVT_MSG,
  CAN_EVT_ERR_PASSIVE,
  CAN_EVT_ERR_WARNING,
  CAN_EVT_ERR_BUS_OFF,
  CAN_EVT_ERR_BUS_FAULT,
  CAN_EVT_ERR_ETC,
} CanEvent_t;

typedef struct
{
  CanMode_t  mode;
  CanFrame_t frame;
  CanBaud_t  baud;
  CanBaud_t  baud_data;
} can_info_t;

typedef enum
{
  CAN_BUS_ACTIVE,
  CAN_BUS_WARNING,
  CAN_BUS_PASSIVE,
  CAN_BUS_OFF,
} CanBusState_t;

// 버스 상태 (PC 프로토콜 CMD_CAN_ERR_INFO 0x0113 과 같은 값)
typedef struct
{
  uint8_t  state;     // CanBusState_t
  uint8_t  lec;       // 마지막 오류: 0 없음, 1 stuff, 2 form, 3 ack, 4 bit1, 5 bit0, 6 CRC
  uint8_t  dlec;      // FD data 구간의 마지막 오류
  uint16_t tec;
  uint16_t rec;       // passive 면 128
  uint32_t bus_off;   // 연 뒤 bus-off 횟수 (자동 복구 횟수)
  uint32_t errors;    // 연 뒤 프로토콜 오류 수
} can_bus_status_t;

// 프로토콜 오류 하나 (PC 프로토콜 오류 레코드, 8.3)
typedef struct
{
  uint32_t t_us;      // 알아챈 시각 (canMicros 축)
  uint8_t  lec;       // 1 stuff, 2 form, 3 ack, 4 bit1, 5 bit0, 6 CRC, 0 알 수 없음
  uint8_t  phase;     // 0 nominal, 1 FD data
  uint8_t  tec;       // 255 에서 멈춤
  uint8_t  rec;
} can_err_rec_t;

// 연 뒤로 센 수 (PC 프로토콜 CAN_STAT 0x0122)
typedef struct
{
  uint32_t rx;
  uint32_t tx;
  uint32_t lost_hw;      // RX FIFO 넘침
  uint32_t lost_queue;   // 드라이버 큐 넘침
  uint32_t tx_drop;      // 못 보냄: 송신 FIFO 가 참 · bus-off · 취소 · one-shot 실패
} can_counters_t;

// 비트 타이밍 (PC 프로토콜 8.5). seg1 = prop + phase1 (tq), 동기 1 tq 는 빼고
typedef struct
{
  uint16_t n_brp;
  uint16_t n_seg1;
  uint8_t  n_seg2;
  uint8_t  n_sjw;
  uint8_t  d_brp;
  uint8_t  d_seg1;
  uint8_t  d_seg2;
  uint8_t  d_sjw;
  uint8_t  tdc_mode;    // 0 끔, 1 자동 (data prescaler ≤ 2 면 offset = prescaler × seg1), 2 직접
  uint8_t  tdc_offset;
  uint8_t  tdc_filter;
} can_timing_t;

typedef struct
{
  uint32_t id;
  uint16_t length;
  uint8_t  data[64];

  CanDlc_t      dlc;
  CanIdType_t   id_type;
  CanFrame_t    frame;
  uint32_t      time_us;   // 프레임 시작(SOF) 시각, µs (canMicros 축). 보낸 것은 실제로 나간 시각
  uint8_t       tx_tag;    // 0 받은 것, 1 PC 가 보낸 것, 2 + n 주기 송신 슬롯 n 이 보낸 것 (송신 확인)
} can_msg_t;





bool     canInit(void);
bool     canOpen(uint8_t ch, CanMode_t mode, CanFrame_t frame, CanBaud_t baud, CanBaud_t baud_data);
bool     canIsOpen(uint8_t ch);
void     canClose(uint8_t ch);
bool     canGetInfo(uint8_t ch, can_info_t *p_info);
bool     canSetFilterType(CanFilterType_t filter_type);
bool     canGetFilterType(CanFilterType_t *p_filter_type);
bool     canConfigFilter(uint8_t ch, uint8_t index, CanIdType_t id_type, uint32_t id, uint32_t id_mask);
CanDlc_t canGetDlc(uint8_t length);
uint8_t  canGetLen(CanDlc_t dlc);

bool     canMsgInit(can_msg_t *p_msg, CanFrame_t frame, CanIdType_t  id_type, CanDlc_t dlc);
uint32_t canMsgAvailable(uint8_t ch);
bool     canMsgWrite(uint8_t ch, can_msg_t *p_msg, uint32_t timeout);
bool     canMsgRead(uint8_t ch, can_msg_t *p_msg);

uint16_t canGetRxErrCount(uint8_t ch);
uint16_t canGetTxErrCount(uint8_t ch);
uint32_t canGetRxCount(uint8_t ch);
uint32_t canGetTxCount(uint8_t ch);
uint32_t canGetError(uint8_t ch);
uint32_t canGetState(uint8_t ch);

bool     canSetOption(uint8_t ch, bool auto_retransmit, bool auto_recovery);
void     canTxAbort(uint8_t ch);
void     canSetTxConfirm(uint8_t ch, bool enable);
bool     canSetTiming(uint8_t ch, const can_timing_t *p_timing);
bool     canGetTiming(uint8_t ch, can_timing_t *p_timing);
uint32_t canMicros(void);
bool     canErrRecPeek(uint8_t ch, can_err_rec_t *p_rec);
bool     canErrRecRead(uint8_t ch, can_err_rec_t *p_rec);
uint32_t canErrRecDropped(uint8_t ch);
bool     canGetCounters(uint8_t ch, can_counters_t *p_cnt);
bool     canGetBusStatus(uint8_t ch, can_bus_status_t *p_status);

void     canErrClear(uint8_t ch);
void     canErrPrint(uint8_t ch);
bool     canUpdate(void);

void     canAttachRxInterrupt(uint8_t ch, bool (*handler)(uint8_t ch, CanEvent_t evt, can_msg_t *arg));
void     canDetachRxInterrupt(uint8_t ch);

bool     canLock(void);
bool     canUnLock(void);

#endif

#ifdef __cplusplus
 }
#endif


#endif 