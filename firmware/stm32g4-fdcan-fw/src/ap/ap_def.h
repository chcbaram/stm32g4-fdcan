#ifndef AP_DEF_H_
#define AP_DEF_H_


#include "hw.h"



typedef struct thread_t_      thread_t;
typedef struct cmd_process_t_ cmd_process_t;


typedef enum
{
  EVENT_MODE_CHANGE,
  EVENT_USB_OPEN,
  EVENT_MAX,
} EventCode_t;



#define AP_EVENT_NODE_MAX           16        
#define AP_EVENT_Q_MAX              8


#define CMD_RS485_OPEN              0x0100
#define CMD_RS485_CLOSE             0x0101
#define CMD_RS485_DATA              0x0102

#define CMD_CAN_OPEN                0x0110
#define CMD_CAN_CLOSE               0x0111
#define CMD_CAN_DATA                0x0112
#define CMD_CAN_ERR_INFO            0x0113
#define CMD_CAN_SET_FILTER          0x0114
#define CMD_CAN_GET_FILTER          0x0115

#define CMD_DEV_INFO                0x0120   // 장치 정보 (프로토콜 판 2)
#define CMD_CAN_RX                  0x0121   // 받은 프레임 묶음 (RX2, TYPE=CAN)
#define CMD_CAN_STAT                0x0122   // 수 · 놓친 수 (RX2, TYPE=EVENT)
#define CMD_CAN_PERIODIC_SET        0x0123   // 보드 주기 송신 슬롯 넣기 · 바꾸기
#define CMD_CAN_PERIODIC_STOP       0x0124   // 슬롯 멈춤 (0xFF = 모두)
#define CMD_CAN_PERIODIC_STAT       0x0125   // 슬롯 보낸 수 · 멈춤 (TYPE=EVENT)
#define CMD_CAN_TIMING_SET          0x0126   // 비트 타이밍 맡기기 (열 때 옵션 bit3 으로 씀)
#define CMD_CAN_TIMING_GET          0x0127   // 지금 들어간 비트 타이밍
#define CMD_CAN_TIMING_CONST        0x0128   // 클럭 · 비트 타이밍 범위 (리눅스 can_bittiming_const 와 같은 항목)

#endif