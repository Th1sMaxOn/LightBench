#include "ao.h"
#include "qpc_bsp.h"
#include "measurement.h"
static QEvtPtr bench_queue[24], light_queue[8], pose_queue[8];
static StackType_t bench_stack[384], light_stack[160], pose_stack[192];
static QF_MPOOL_EL(BenchEvent) event_pool[32];
void qpc_app_start(void) {
    /* FreeRTOS task critical sections intentionally keep interrupts masked
     * before the scheduler. Complete HAL timebase-dependent startup first. */
    qpc_board_init();
    QF_init();
    QF_poolInit(event_pool,sizeof(event_pool),sizeof(BenchEvent));
    bench_ao_ctor(); light_ao_ctor(); pose_ao_ctor();
    QActive_setAttr(AO_Bench,TASK_NAME_ATTR,"Bench");
    QActive_setAttr(AO_Light,TASK_NAME_ATTR,"Light");
    QActive_setAttr(AO_Pose,TASK_NAME_ATTR,"Pose");
    QActive_start(AO_Bench,QF_prioSpec(1,2),bench_queue,Q_DIM(bench_queue),bench_stack,sizeof(bench_stack),0);
    QActive_start(AO_Light,QF_prioSpec(2,3),light_queue,Q_DIM(light_queue),light_stack,sizeof(light_stack),0);
    QActive_start(AO_Pose,QF_prioSpec(3,3),pose_queue,Q_DIM(pose_queue),pose_stack,sizeof(pose_stack),0);
    measurement_paint();
    (void)QF_run();
}
