/* 自动生成：py -3 tools/gen_event_map.py --family wa55 —— 不要手改。
 * 事件来源：spec/generated/event-table.json（从 02_Source 生产代码抽取）
 * 位语义：  spec/generated/interrupt-matrix.json（规范名 + 该族启用位）
 *
 * 官方《05-PCIE中断与驱动通用化处理》四级链路里 Kernel Event 层的**数据**：
 *   中断位 -> 事件 ID。core 只判定该置哪个事件，实际 KeSetEvent 由 HAL 实现
 *   （src/hal/hal_event.h）—— core 不含 OS 头（AGENTS.md R4）。
 */
#ifndef PCIE_EVENT_MAP_H
#define PCIE_EVENT_MAP_H

#include "kint.h"
#include "profile/active.h"

/* 事件 ID（0 = 无） */
enum pcie_event_id {
  PCIE_EVENT_NONE = 0,
  PCIE_EVENT_DMAEVENT = 1,
  PCIE_EVENT_ECGEVENT = 2,
  PCIE_EVENT_EXTENDPROBEAAEVENT = 3,
  PCIE_EVENT_EXTENDPROBEABEVENT = 4,
  PCIE_EVENT_EXTENDPROBEACEVENT = 5,
  PCIE_EVENT_EXTENDPROBEBAEVENT = 6,
  PCIE_EVENT_EXTENDPROBEBBEVENT = 7,
  PCIE_EVENT_EXTENDPROBEBCEVENT = 8,
  PCIE_EVENT_GATHEREVENT = 9,
  PCIE_EVENT_HOTPLUGEVENT = 10,
  PCIE_EVENT_LCDEVENT = 11,
  PCIE_EVENT_NGSERROREVENT = 12,
  PCIE_EVENT_NGSEVENT = 13,
  PCIE_EVENT_PROBEBTN3BTNEVENT = 14,
  PCIE_EVENT_PROBEBTNA0EVENT = 15,
  PCIE_EVENT_PROBEBTNA0UPEVENT = 16,
  PCIE_EVENT_PROBEBTNA1EVENT = 17,
  PCIE_EVENT_PROBEBTNA1UPEVENT = 18,
  PCIE_EVENT_PROBEBTNA2EVENT = 19,
  PCIE_EVENT_PROBEBTNA2UPEVENT = 20,
  PCIE_EVENT_PROBEBTNB0EVENT = 21,
  PCIE_EVENT_PROBEBTNB0UPEVENT = 22,
  PCIE_EVENT_PROBEBTNB1EVENT = 23,
  PCIE_EVENT_PROBEBTNB1UPEVENT = 24,
  PCIE_EVENT_PROBEBTNB2EVENT = 25,
  PCIE_EVENT_PROBEBTNB2UPEVENT = 26,
  PCIE_EVENT_PROBEEVENT = 27,
  PCIE_EVENT_UPLOADEVENT = 28,
  PCIE_EVENT_ID_COUNT
};

/* 每个事件的触发规则：
 *   bits   : 触发位掩码。1 位 = 单 bit 触发；多位 = 位或（任一命中即触发）
 *   combo0 : 组合触发第 0 组（全部命中才触发）；0 = 无
 *   combo1 : 组合触发第 1 组
 *   state  : 1 = 由状态触发（上传完成在 UploadDpc 里无条件置位）
 */
typedef struct pcie_event_rule {
  const char *name;
  uint32_t bits;
  uint32_t combo0;
  uint32_t combo1;
  uint32_t state;
} pcie_event_rule;

static const pcie_event_rule pcie_event_rules[] = {
  { "pDmaEvent", 0x00000180u, 0x00000000u, 0x00000000u, 0u },
  { "pEcgEvent", 0x00800000u, 0x00000000u, 0x00000000u, 0u },
  { "pExtendProbeAAEvent", 0x04000000u, 0x00000000u, 0x00000000u, 0u },
  { "pExtendProbeABEvent", 0x08000000u, 0x00000000u, 0x00000000u, 0u },
  { "pExtendProbeACEvent", 0x10000000u, 0x00000000u, 0x00000000u, 0u },
  { "pExtendProbeBAEvent", 0x20000000u, 0x00000000u, 0x00000000u, 0u },
  { "pExtendProbeBBEvent", 0x40000000u, 0x00000000u, 0x00000000u, 0u },
  { "pExtendProbeBCEvent", 0x80000000u, 0x00000000u, 0x00000000u, 0u },
  { "pGatherEvent", 0x00000001u, 0x00000000u, 0x00000000u, 0u },
  { "pHotplugEvent", 0x00000200u, 0x00000000u, 0x00000000u, 0u },
  { "pLcdEvent", 0x00000020u, 0x00000000u, 0x00000000u, 0u },
  { "pNgsErrorEvent", 0x01000000u, 0x00000000u, 0x00000000u, 0u },
  { "pNgsEvent", 0x00010000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtn3BtnEvent", 0x00000000u, 0x0000E000u, 0x00001C00u, 0u },
  { "pProbeBtnA0Event", 0x00000400u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnA0UpEvent", 0x00020000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnA1Event", 0x00000800u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnA1UpEvent", 0x00040000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnA2Event", 0x00001000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnA2UpEvent", 0x00080000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnB0Event", 0x00002000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnB0UpEvent", 0x00100000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnB1Event", 0x00004000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnB1UpEvent", 0x00200000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnB2Event", 0x00008000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeBtnB2UpEvent", 0x00400000u, 0x00000000u, 0x00000000u, 0u },
  { "pProbeEvent", 0x00000040u, 0x00000000u, 0x00000000u, 0u },
  { "pUploadEvent", 0x00000000u, 0x00000000u, 0x00000000u, 1u },
};
#define PCIE_EVENT_RULE_COUNT 28u

/* 事件名 -> ID。名字比较不依赖 libc（core 不引入字符串库）。 */
static inline uint32_t pcie_event_id_by_name(const char *name) {
  uint32_t i, j;
  if (!name) return PCIE_EVENT_NONE;
  for (i = 0; i < PCIE_EVENT_RULE_COUNT; i++) {
    const char *a = pcie_event_rules[i].name;
    const char *b = name;
    for (j = 0; a[j] && b[j]; j++) {
      if (a[j] != b[j]) break;
    }
    if (a[j] == 0 && b[j] == 0) return i + 1u;
  }
  return PCIE_EVENT_NONE;
}

/* SET/CLEAR IOCTL -> 事件名。生产是 switch 里逐条 case（cpp:290-343），
 * 这里按事件表生成映射，core 侧不再写 if。 */
typedef struct pcie_event_ioctl_entry {
  const char *ioctl;   /* IOCTRL_*_EVENT */
  const char *event;   /* pXxxEvent */
  int is_set;          /* 1 = SET（注册），0 = CLEAR（注销） */
} pcie_event_ioctl_entry;

static const pcie_event_ioctl_entry pcie_event_ioctl_map[] = {
  { "IOCTRL_SET_DMA_EVENT", "pDmaEvent", 1 },
  { "IOCTRL_SET_ECG_EVENT", "pEcgEvent", 1 },
  { "IOCTRL_CLEAR_ECG_EVENT", "pEcgEvent", 0 },
  { "IOCTRL_SET_EXTEND_PROBE_BTN_AA_EVENT", "pExtendProbeAAEvent", 1 },
  { "IOCTRL_CLEAR_EXTEND_PROBE_BTN_AA_EVENT", "pExtendProbeAAEvent", 0 },
  { "IOCTRL_SET_EXTEND_PROBE_BTN_AB_EVENT", "pExtendProbeABEvent", 1 },
  { "IOCTRL_CLEAR_EXTEND_PROBE_BTN_AB_EVENT", "pExtendProbeABEvent", 0 },
  { "IOCTRL_SET_EXTEND_PROBE_BTN_AC_EVENT", "pExtendProbeACEvent", 1 },
  { "IOCTRL_CLEAR_EXTEND_PROBE_BTN_AC_EVENT", "pExtendProbeACEvent", 0 },
  { "IOCTRL_SET_EXTEND_PROBE_BTN_BA_EVENT", "pExtendProbeBAEvent", 1 },
  { "IOCTRL_CLEAR_EXTEND_PROBE_BTN_BA_EVENT", "pExtendProbeBAEvent", 0 },
  { "IOCTRL_SET_EXTEND_PROBE_BTN_BB_EVENT", "pExtendProbeBBEvent", 1 },
  { "IOCTRL_CLEAR_EXTEND_PROBE_BTN_BB_EVENT", "pExtendProbeBBEvent", 0 },
  { "IOCTRL_SET_EXTEND_PROBE_BTN_BC_EVENT", "pExtendProbeBCEvent", 1 },
  { "IOCTRL_CLEAR_EXTEND_PROBE_BTN_BC_EVENT", "pExtendProbeBCEvent", 0 },
  { "IOCTRL_SET_GATHER_EVENT", "pGatherEvent", 1 },
  { "IOCTRL_SET_HOTPLUG_EVENT", "pHotplugEvent", 1 },
  { "IOCTRL_SET_LCD_EVENT", "pLcdEvent", 1 },
  { "IOCTRL_CLEAR_LCD_EVENT", "pLcdEvent", 0 },
  { "IOCTRL_SET_NGS_ERROR_EVENT", "pNgsErrorEvent", 1 },
  { "IOCTRL_CLEAR_NGS_ERROR_EVENT", "pNgsErrorEvent", 0 },
  { "IOCTRL_SET_NGS_EVENT", "pNgsEvent", 1 },
  { "IOCTRL_CLEAR_NGS_EVENT", "pNgsEvent", 0 },
  { "IOCTRL_SET_PROBE_BTN_3BTN_EVENT", "pProbeBtn3BtnEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_3BTN_EVENT", "pProbeBtn3BtnEvent", 0 },
  { "IOCTRL_SET_PROBE_BTN_A0_EVENT", "pProbeBtnA0Event", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_A0_EVENT", "pProbeBtnA0Event", 0 },
  { "IOCTRL_SET_PROBE_BTN_A0UP_EVENT", "pProbeBtnA0UpEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_A0UP_EVENT", "pProbeBtnA0UpEvent", 0 },
  { "IOCTRL_SET_PROBE_BTN_A1_EVENT", "pProbeBtnA1Event", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_A1_EVENT", "pProbeBtnA1Event", 0 },
  { "IOCTRL_SET_PROBE_BTN_A1UP_EVENT", "pProbeBtnA1UpEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_A1UP_EVENT", "pProbeBtnA1UpEvent", 0 },
  { "IOCTRL_SET_PROBE_BTN_A2_EVENT", "pProbeBtnA2Event", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_A2_EVENT", "pProbeBtnA2Event", 0 },
  { "IOCTRL_SET_PROBE_BTN_A2UP_EVENT", "pProbeBtnA2UpEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_A2UP_EVENT", "pProbeBtnA2UpEvent", 0 },
  { "IOCTRL_SET_PROBE_BTN_B0_EVENT", "pProbeBtnB0Event", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_B0_EVENT", "pProbeBtnB0Event", 0 },
  { "IOCTRL_SET_PROBE_BTN_B0UP_EVENT", "pProbeBtnB0UpEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_B0UP_EVENT", "pProbeBtnB0UpEvent", 0 },
  { "IOCTRL_SET_PROBE_BTN_B1_EVENT", "pProbeBtnB1Event", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_B1_EVENT", "pProbeBtnB1Event", 0 },
  { "IOCTRL_SET_PROBE_BTN_B1UP_EVENT", "pProbeBtnB1UpEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_B1UP_EVENT", "pProbeBtnB1UpEvent", 0 },
  { "IOCTRL_SET_PROBE_BTN_B2_EVENT", "pProbeBtnB2Event", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_B2_EVENT", "pProbeBtnB2Event", 0 },
  { "IOCTRL_SET_PROBE_BTN_B2UP_EVENT", "pProbeBtnB2UpEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_BTN_B2UP_EVENT", "pProbeBtnB2UpEvent", 0 },
  { "IOCTRL_SET_PROBE_EVENT", "pProbeEvent", 1 },
  { "IOCTRL_CLEAR_PROBE_EVENT", "pProbeEvent", 0 },
  { "IOCTRL_SET_UPLOAD_EVENT", "pUploadEvent", 1 },
  { "IOCTRL_CLEAR_DMA_EVENT",     "pDmaEvent",     0 },
  { "IOCTRL_CLEAR_UPLOAD_EVENT",  "pUploadEvent",  0 },
  { "IOCTRL_CLEAR_GATHER_EVENT",  "pGatherEvent",  0 },
  { "IOCTRL_CLEAR_HOTPLUG_EVENT", "pHotplugEvent", 0 },
};
#define PCIE_EVENT_IOCTL_MAP_COUNT 56u

/* IOCTL 名 -> 事件 ID（找不到返回 PCIE_EVENT_NONE） */
static inline uint32_t pcie_event_id_by_ioctl(const char *ioctl) {
  uint32_t i, j;
  if (!ioctl) return PCIE_EVENT_NONE;
  for (i = 0; i < PCIE_EVENT_IOCTL_MAP_COUNT; i++) {
    const char *a = pcie_event_ioctl_map[i].ioctl;
    const char *b = ioctl;
    for (j = 0; a[j] && b[j]; j++) {
      if (a[j] != b[j]) break;
    }
    if (a[j] == 0 && b[j] == 0) return pcie_event_id_by_name(pcie_event_ioctl_map[i].event);
  }
  return PCIE_EVENT_NONE;
}

/* 该 IOCTL 是 SET（注册）还是 CLEAR（注销） */
static inline int pcie_event_ioctl_is_set(const char *ioctl) {
  uint32_t i, j;
  if (!ioctl) return 0;
  for (i = 0; i < PCIE_EVENT_IOCTL_MAP_COUNT; i++) {
    const char *a = pcie_event_ioctl_map[i].ioctl;
    const char *b = ioctl;
    for (j = 0; a[j] && b[j]; j++) {
      if (a[j] != b[j]) break;
    }
    if (a[j] == 0 && b[j] == 0) return pcie_event_ioctl_map[i].is_set;
  }
  return 0;
}

/* 该事件是否由中断位触发。 */
static inline int pcie_event_has_bit_trigger(uint32_t event_id) {
  if (event_id == PCIE_EVENT_NONE || event_id > PCIE_EVENT_RULE_COUNT) return 0;
  const pcie_event_rule *r = &pcie_event_rules[event_id - 1u];
  return (r->bits != 0u || r->combo0 != 0u || r->combo1 != 0u) ? 1 : 0;
}

#endif /* PCIE_EVENT_MAP_H */
