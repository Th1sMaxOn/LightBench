#include "ao.h"
#include "qpc_bsp.h"
typedef struct {
    QActive super;
    QTimeEvt release, deadline;
    uint32_t started;
    unsigned period;
    uint8_t missed;
} LightAO;
static LightAO light;
QActive * const AO_Light = &light.super;
static QState initial(LightAO *,void const *);
static QState active(LightAO *,QEvt const *);
static QState idle(LightAO *,QEvt const *);
static QState converting(LightAO *,QEvt const *);
static uint32_t ticks(unsigned ms) { return (ms*LAB4_TICK_HZ+999u)/1000u; }
void light_ao_ctor(void) {
    QActive_ctor(&light.super,Q_STATE_CAST(&initial));
    QTimeEvt_ctorX(&light.release,&light.super,RELEASE_SIG,0);
    QTimeEvt_ctorX(&light.deadline,&light.super,DEADLINE_SIG,0);
    light.period=20;
}
static void submit(LightAO *me,uint16_t raw,bool ok,uint32_t at) {
    BenchEvent *e=Q_NEW(BenchEvent,LIGHT_SIG);
    e->at=at;e->release=me->started;e->raw=raw;e->result=ok?0:1;e->value=me->missed;me->missed=0;
    QACTIVE_POST(AO_Bench,&e->super,me);
}
static QState initial(LightAO *me,void const *p) {
    (void)p; return Q_TRAN(&active);
}
static QState active(LightAO *me,QEvt const *e) {
    switch(e->sig) {
    case Q_ENTRY_SIG: QTimeEvt_armX(&me->release,ticks(me->period),ticks(me->period)); return Q_HANDLED();
    case Q_INIT_SIG: return Q_TRAN(&idle);
    case PERIOD_SIG:
        me->period=((BenchEvent const *)e)->value;
        (void)QTimeEvt_disarm(&me->release);
        QTimeEvt_armX(&me->release,ticks(me->period),ticks(me->period));
        return Q_HANDLED();
    default: return Q_SUPER(&QHsm_top);
    }
}
static QState idle(LightAO *me,QEvt const *e) {
    if(e->sig==RELEASE_SIG) { me->started=qpc_ms(); return Q_TRAN(&converting); }
    return Q_SUPER(&active);
}
static QState converting(LightAO *me,QEvt const *e) {
    switch(e->sig) {
    case Q_ENTRY_SIG: qpc_adc_start();QTimeEvt_armX(&me->deadline,ticks(2),0);return Q_HANDLED();
    case Q_EXIT_SIG: (void)QTimeEvt_disarm(&me->deadline);qpc_adc_cancel();return Q_HANDLED();
    case ADC_DONE_SIG:{BenchEvent const *a=(BenchEvent const *)e;submit(me,a->raw,a->result==0,a->at);return Q_TRAN(&idle);}
    case DEADLINE_SIG: submit(me,0,false,qpc_ms());return Q_TRAN(&idle);
    case RELEASE_SIG: if(me->missed<255)++me->missed;return Q_HANDLED();
    default:return Q_SUPER(&active);
    }
}
