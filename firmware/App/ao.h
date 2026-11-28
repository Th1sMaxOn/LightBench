#ifndef LIGHTBENCH_AO_H
#define LIGHTBENCH_AO_H
#include "qpc.h"
enum {
    PULSE_SIG = Q_USER_SIG, RELEASE_SIG, DEADLINE_SIG, ADC_DONE_SIG,
    LIGHT_SIG, POSE_SIG, RX_SIG, TX_READY_SIG, BUS_STEP_SIG,
    PERIOD_SIG, ADDRESS_SIG, SELFTEST_SIG, PROBE_SIG, BUS_RX_SIG
};
typedef struct {
    QEvt super;
    uint32_t at, release;
    int32_t mg[3];
    uint16_t raw;
    uint8_t result, value;
} BenchEvent;
/* Driver owns this event until the receive IRQ has filled all bytes. */
typedef struct {
    QEvt super;
    uint32_t at;
    uint16_t generation;
    uint8_t count,received,data[14];
} BusRxEvent;
extern QActive * const AO_Bench;
extern QActive * const AO_Light;
extern QActive * const AO_Pose;
void bench_ao_ctor(void);
void light_ao_ctor(void);
void pose_ao_ctor(void);
void qpc_app_start(void);
#endif
