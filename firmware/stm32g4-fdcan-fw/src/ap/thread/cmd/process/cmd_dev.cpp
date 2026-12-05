// 장치 정보 (CMD_DEV_INFO 0x0120, 프로토콜 판 2). 규격: baram-can-studio docs/15-device-protocol.md 4 절
//
// PC 가 연결하면 가장 먼저 묻는다. 판 1 펌웨어는 이 명령을 몰라 ERR_CMD_NO_CMD 로 답하고, PC 는 판 1 로 본다.

#include "ap_def.h"
#include "cmd/cmd_thread.h"


#define DEV_PROTO_VERSION     2

// 기능 비트 (features)
#define DEV_FEATURE_FD          (1 << 0)
#define DEV_FEATURE_MODES       (1 << 1)
#define DEV_FEATURE_HW_FILTER   (1 << 2)
#define DEV_FEATURE_BUS_STATUS  (1 << 3)
#define DEV_FEATURE_LED         (1 << 4)
#define DEV_FEATURE_FW_UPDATE   (1 << 5)
#define DEV_FEATURE_OPEN_FLAGS  (1 << 6)    // CAN_OPEN 다섯째 바이트 (자동 재전송 · bus-off 복구)
#define DEV_FEATURE_RX2         (1 << 7)    // 정밀 수신: µs 시각 · 묶음 CAN_RX · CAN_STAT
#define DEV_FEATURE_PERIODIC    (1 << 8)    // 보드 주기 송신 (슬롯 수는 오프셋 3)
#define DEV_FEATURE_TX_CONFIRM  (1 << 9)    // 송신 확인: RX2 로 열면 실제로 나간 프레임만 TX 레코드로
#define DEV_FEATURE_BIT_TIMING  (1 << 10)   // 비트 타이밍 직접 정하기 · 되읽기 · 범위 (CAN_TIMING_*)
#define DEV_PERIODIC_SLOTS      8

// 펌웨어 이미지 최대 크기: 앱 자리(0x08006400 ~ 0x0801E000). 넘으면 EEPROM 영역을 덮는다.
#define DEV_FW_MAX            (0x0801E000 - 0x08006400)


static bool cmdDevInfo(cmd_t *p_cmd);

__attribute__((section(".cmd_process")))
static volatile cmd_process_t cmd_obj[] =
  {
    {PKT_TYPE_CMD,  "CMD_DEV_INFO",  CMD_DEV_INFO,  cmdDevInfo},
  };


static void putU16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void putU32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static void putStr(uint8_t *p, const char *str, uint32_t size)
{
  memset(p, 0, size);
  strncpy((char *)p, str, size - 1);
}

bool cmdDevInfo(cmd_t *p_cmd)
{
  uint8_t buf[92];
  uint32_t features;

  (void)cmd_obj;

  features = DEV_FEATURE_FD | DEV_FEATURE_MODES | DEV_FEATURE_HW_FILTER |
             DEV_FEATURE_BUS_STATUS | DEV_FEATURE_LED | DEV_FEATURE_FW_UPDATE |
             DEV_FEATURE_OPEN_FLAGS | DEV_FEATURE_RX2 | DEV_FEATURE_PERIODIC | DEV_FEATURE_TX_CONFIRM |
             DEV_FEATURE_BIT_TIMING;

  memset(buf, 0, sizeof(buf));
  putU16(&buf[0], DEV_PROTO_VERSION);
  buf[2] = HW_CAN_MAX_CH;
  buf[3] = DEV_PERIODIC_SLOTS;
  putU32(&buf[4], features);
  putU32(&buf[8], HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_FDCAN));
  putU32(&buf[12], *(volatile uint32_t *)(UID_BASE + 0));
  putU32(&buf[16], *(volatile uint32_t *)(UID_BASE + 4));
  putU32(&buf[20], *(volatile uint32_t *)(UID_BASE + 8));
  putStr(&buf[24], _DEF_BOARD_MODEL, 32);
  putStr(&buf[56], _DEF_FIRMWARE_VERSION, 32);
  putU32(&buf[88], DEV_FW_MAX);

  cmdObj()->sendResp(p_cmd, OK, buf, sizeof(buf));
  return true;
}
