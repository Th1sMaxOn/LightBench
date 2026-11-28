#include "ao.h"
#include "bench.h"
#include "protocol.h"
#include "point_store.h"
#include "qpc_bsp.h"
#include "measurement.h"
#include "text_format.h"
#include "build_identity.h"
#include <stdarg.h>
#include <string.h>
typedef struct {uint32_t sum_lo,sum_hi,n,min,max;} Timing;
static uint64_t timing_sum(Timing const *s){return ((uint64_t)s->sum_hi<<32)|s->sum_lo;}
enum {M_LOOP,M_ADC,M_IMU,M_RETRY,M_RX,M_BUTTON,M_STORE,M_EXPORT,M_STATUS,
      M_ADC_INTERVAL,M_IMU_INTERVAL,M_REACTION,M_COUNT};
typedef struct {
    QActive super;QTimeEvt pulse;
    LightBench data;PointSnapshot snapshot;PointStore store;
    PointStoreWork flash_job;CommandReader reader;
    Timing timing[M_COUNT];
    char tx[1024];unsigned head,tail;
    uint32_t last_status,epoch,busy,rx_errors,tx_lost,seen_rx_lost;
    uint32_t previous_adc,previous_imu,missed_adc,missed_imu;
    uint32_t export_crc,flash_started;
    uint32_t irq_n,irq_max;
    unsigned report_at,export_row,export_stage,period;
    bool exporting,flash_waiting,tx_busy,boot_sent;
} BenchAO;
static BenchAO bench;
QActive * const AO_Bench=&bench.super;
static QState initial(BenchAO *,void const *);
static QState active(BenchAO *,QEvt const *);
static QState stopped(BenchAO *,QEvt const *);
static QState running(BenchAO *,QEvt const *);
static unsigned tx_free(BenchAO const *me){return (me->tail-me->head-1u)&1023u;}
static bool line(BenchAO *me,char const *fmt,...){
    char text[384];va_list a;va_start(a,fmt);int n=lb_vsnprintf(text,sizeof(text),fmt,a);va_end(a);
    if(n<0||n>=(int)sizeof(text)||(unsigned)n>tx_free(me)){++me->tx_lost;return false;}
    for(int i=0;i<n;++i){me->tx[me->head]=text[i];me->head=(me->head+1u)&1023u;}
    if(!me->tx_busy){me->tx_busy=true;qpc_uart_enable_tx();}return true;
}
static void metric(BenchAO *me,unsigned id,uint32_t dt){
    Timing *s=&me->timing[id];if(!s->n||dt<s->min)s->min=dt;if(dt>s->max)s->max=dt;uint32_t before=s->sum_lo;s->sum_lo+=dt;s->sum_hi+=s->sum_lo<before;++s->n;
}
static void measured(BenchAO *me,unsigned id,uint32_t start){uint32_t dt=measurement_us()-start;metric(me,id,dt);me->busy+=dt;}
static char const *result_name(BenchResult r){static char const *names[]={"ok","already_running","not_running","adc_unavailable","ids_exhausted"};return names[r];}
static char const *angle_text(uint16_t a,char b[16]){if(a==ANGLE_INVALID)return "invalid";lb_snprintf(b,16,"%u",a);return b;}
static void status(BenchAO *me,uint32_t now){
    LightBench *b=&me->data;PointStore *s=&me->store;char angle[16];ReferencePoint p=bench_observe(b,now);
    (void)line(me,"status ms=%lu series=%lu running=%u adc=%u raw=%u light_ms=%lu imu=%u angle_cdeg=%s pose_ms=%lu flags=%u points=%u overwritten=%lu rx_lost=%lu tx_lost=%lu store=flash pending=%u committed=%lu rejected=%lu lost=%lu failed=%u\r\n",
        (unsigned long)now,(unsigned long)b->series,b->running,b->light.valid,b->light.raw,(unsigned long)b->light.time_ms,
        b->pose.valid,angle_text(b->pose.angle_cdeg,angle),(unsigned long)b->pose.time_ms,p.flags,b->history.count,
        (unsigned long)b->history.overwritten,(unsigned long)(me->rx_errors+qpc_rx_lost),(unsigned long)me->tx_lost,
        s->count,(unsigned long)s->last_sequence,(unsigned long)s->rejected,(unsigned long)s->lost,s->failed);
}
static void summary(BenchAO *me,char const *reason){
    LightBench *b=&me->data;SeriesStats *s=&b->stats;char angle[16],raw[16];char const *mean="empty";
    if(s->light_count){lb_snprintf(raw,sizeof(raw),"%lu",(unsigned long)(s->raw_sum/s->light_count));mean=raw;}
    (void)line(me,"summary series=%lu reason=%s adc_n=%lu pose_n=%lu angle_n=%lu mean_raw=%s min_raw=%u max_raw=%u mean_cdeg=%s\r\n",
        (unsigned long)b->series,reason,(unsigned long)s->light_count,(unsigned long)s->pose_count,(unsigned long)s->angle_count,
        mean,s->light_count?s->raw_min:0u,s->light_count?s->raw_max:0u,
        angle_text(s->angle_count?(uint16_t)(s->angle_sum/s->angle_count):ANGLE_INVALID,angle));
    (void)line(me,"quality adc_fail=%lu imu_fail=%lu adc_gaps=%lu pose_gaps=%lu\r\n",(unsigned long)s->light_failures,
        (unsigned long)s->pose_failures,(unsigned long)s->light_gaps,(unsigned long)s->pose_gaps);
}
static void request(QActive *target,enum_t sig,uint8_t value){BenchEvent *e=Q_NEW(BenchEvent,sig);e->value=value;QACTIVE_POST(target,&e->super,AO_Bench);}
static void qstat(BenchAO *me){
    (void)line(me,"QSTAT ms=%lu bench_peak=%u light_peak=%u pose_peak=%u pool_free=%u pool_min=%u rx_drop=%lu adc_drop=%lu\r\n",
        (unsigned long)qpc_ms(),qpc_queue_peak(0),qpc_queue_peak(1),qpc_queue_peak(2),QF_getPoolFree(1),QF_getPoolMin(1),
        (unsigned long)qpc_rx_lost,(unsigned long)qpc_adc_lost);
}
static void tasks(BenchAO *me){
    QpcTaskInfo s[4];uint32_t total;unsigned n=qpc_task_snapshot(s,&total);
    for(unsigned i=0;i<n;++i)(void)line(me,"TASK name=%s runtime_us=%lu free_min_bytes=%u priority=%u\r\n",
        s[i].name,(unsigned long)s[i].runtime,(unsigned)s[i].free_stack,(unsigned)s[i].priority);
    (void)line(me,"OS total_us=%lu heap_free=0 heap_min=0 heap_total=0 tick_n=%lu tick_sum_us=%lu tick_max_us=%lu irq_n=%lu irq_max_us=%lu sample_lost=%lu\r\n",
        (unsigned long)total,(unsigned long)qpc_tick_n,(unsigned long)qpc_tick_sum,(unsigned long)qpc_tick_max,
        (unsigned long)me->irq_n,(unsigned long)me->irq_max,(unsigned long)qpc_adc_lost);
}
static void execute(BenchAO *me,BenchCommand c,uint32_t now){
    switch(c){
    case CMD_METRICS:me->report_at=0;break;
    case CMD_METRICS_RESET:
        memset(me->timing,0,sizeof(me->timing));me->busy=0;me->epoch=measurement_us();
        me->previous_adc=me->previous_imu=me->missed_adc=me->missed_imu=0;
        (void)line(me,"metrics_reset us=%lu\r\n",(unsigned long)me->epoch);break;
    case CMD_PERIOD20:case CMD_PERIOD10:case CMD_PERIOD5:case CMD_PERIOD2:case CMD_PERIOD1:{
        static uint8_t const periods[]={20,10,5,2,1};me->period=periods[c-CMD_PERIOD20];
        request(AO_Light,PERIOD_SIG,me->period);request(AO_Pose,PERIOD_SIG,me->period);
        (void)line(me,"period_ms=%u\r\n",me->period);break;
    }
    case CMD_RUN:(void)line(me,"reply=run result=%s ms=%lu\r\n",result_name(bench_run(&me->data,now)),(unsigned long)now);break;
    case CMD_STOP:{BenchResult r=bench_stop(&me->data,now);(void)line(me,"reply=stop result=%s ms=%lu\r\n",result_name(r),(unsigned long)now);if(r==BENCH_OK)summary(me,"command");break;}
    case CMD_STATUS:status(me,now);break;
    case CMD_EXPORT:
        if(me->exporting)(void)line(me,"reply=export result=busy\r\n");
        else{records_snapshot(&me->data.history,&me->snapshot);me->export_crc=UINT32_MAX;me->exporting=true;me->export_row=me->export_stage=0;}break;
    case CMD_SELFTEST:request(AO_Pose,SELFTEST_SIG,0);break;
    case CMD_ADDR68:case CMD_ADDR69:
        request(AO_Pose,ADDRESS_SIG,c==CMD_ADDR68?0x68:0x69);bench_pose(&me->data,0,false,now);
        (void)line(me,"reply=imuaddr address=%u\r\n",c==CMD_ADDR68?104:105);break;
    case CMD_TASKS:tasks(me);break;
    case CMD_STACK:(void)line(me,"STACK ms=%lu msp_used=%lu\r\n",(unsigned long)now,(unsigned long)measurement_stack());tasks(me);break;
    case CMD_QSTAT:qstat(me);break;
    case CMD_UNKNOWN:case CMD_BAD_LINE:(void)line(me,"reply=error reason=%s\r\n",c==CMD_UNKNOWN?"unknown_command":"invalid_line");break;
    default:break;
    }
}
static void export_step(BenchAO *me){
    if(!me->exporting||tx_free(me)<768)return;
    if(me->export_stage==0){
        (void)line(me,"export_begin count=%u overwritten=%lu format=LB1_le_28 crc=IEEE\r\nseq,series,mark_ms,light_ms,pose_ms,raw,angle_cdeg,flags,reserved\r\n",me->snapshot.count,(unsigned long)me->snapshot.overwritten);me->export_stage=1;
    }else if(me->export_row<me->snapshot.count){
        ReferencePoint const *p=&me->snapshot.items[me->export_row++];me->export_crc=records_crc_append(me->export_crc,p);
        (void)line(me,"%lu,%lu,%lu,%lu,%lu,%u,%u,%u,%u\r\n",(unsigned long)p->sequence,(unsigned long)p->series,(unsigned long)p->mark_ms,
            (unsigned long)p->light_ms,(unsigned long)p->pose_ms,p->raw,p->angle_cdeg,p->flags,p->reserved);
    }else{(void)line(me,"export_end count=%u crc32=%08lx\r\n",me->snapshot.count,(unsigned long)(me->export_crc^UINT32_MAX));me->exporting=false;}
}
static void flash_step(BenchAO *me){
    uint32_t committed=me->store.committed;
    if(me->flash_waiting){
        int r=qpc_flash_poll(&me->flash_job);
        if(!r&&qpc_ms()-me->flash_started<500)return;
        if(!r)qpc_flash_abort();
        point_store_complete(&me->store,r==1);me->flash_waiting=false;
    }else if(point_store_next(&me->store,&me->flash_job)){
        me->flash_started=qpc_ms();
        if(qpc_flash_begin(&me->flash_job))me->flash_waiting=true;
        else point_store_complete(&me->store,false);
    }else return;
    if(me->store.committed!=committed)(void)line(me,"persist seq=%lu us=%lu pending=%u\r\n",(unsigned long)me->store.last_sequence,(unsigned long)measurement_us(),me->store.count);
    if(me->store.failed)(void)line(me,"fault=flash seq=%lu pending=%u\r\n",(unsigned long)me->store.last_sequence,me->store.count);
}
static void report_step(BenchAO *me){
    if(me->report_at>M_COUNT+1||tx_free(me)<768)return;
    static char const *names[]={"loop","adc","imu","retry","rx","button","store","export","status","adc_interval","imu_interval","reaction"};
    if(me->report_at<M_COUNT){Timing *s=&me->timing[me->report_at];
        (void)line(me,"METRIC name=%s n=%lu min_us=%lu avg_us=%lu max_us=%lu\r\n",names[me->report_at],(unsigned long)s->n,(unsigned long)s->min,(unsigned long)(s->n?timing_sum(s)/s->n:0),(unsigned long)s->max);
    }else if(me->report_at==M_COUNT){
        (void)line(me,"MEASURE us=%lu elapsed_us=%lu busy_us=%lu missed_adc=%lu missed_imu=%lu stack=%lu heap=0 period_ms=%u rx_lost=%lu tx_lost=%lu hal_ms=%lu resolution_us=1000\r\n",
            (unsigned long)measurement_us(),(unsigned long)(measurement_us()-me->epoch),(unsigned long)me->busy,(unsigned long)me->missed_adc,
            (unsigned long)me->missed_imu,(unsigned long)measurement_stack(),me->period,(unsigned long)(me->rx_errors+qpc_rx_lost),(unsigned long)me->tx_lost,(unsigned long)qpc_ms());
    }else{tasks(me);qstat(me);}
    ++me->report_at;
}
void bench_ao_ctor(void){
    QActive_ctor(&bench.super,Q_STATE_CAST(&initial));QTimeEvt_ctorX(&bench.pulse,&bench.super,PULSE_SIG,0);
    bench_init(&bench.data);bench.report_at=M_COUNT+2;bench.period=20;bench.epoch=measurement_us();
    point_store_open(&bench.store,qpc_flash_reader(),&bench.data.history,&bench.data.series,&bench.data.sequence);
}
static QState initial(BenchAO *me,void const *p){(void)p;return Q_TRAN(&active);}
static QState active(BenchAO *me,QEvt const *e){
    uint32_t start=measurement_us(),now=qpc_ms();bool was_running=me->data.running;
    switch(e->sig){
    case Q_ENTRY_SIG:
        QTimeEvt_armX(&me->pulse,1,1);
        return Q_HANDLED();
    case Q_INIT_SIG:return Q_TRAN(&stopped);
    case TX_READY_SIG:
        if(me->tail!=me->head){qpc_uart_put(me->tx[me->tail]);me->tail=(me->tail+1u)&1023u;qpc_uart_enable_tx();}
        else me->tx_busy=false;
        return Q_HANDLED();
    case RX_SIG:{
        BenchEvent const *a=(BenchEvent const *)e;
        uint32_t latency=(now-a->at)*1000u;++me->irq_n;if(latency>me->irq_max)me->irq_max=latency;
        if(a->result){++me->rx_errors;protocol_overflow(&me->reader);}
        uint32_t dropped=a->release; /* Apply losses in receive order, even with queued delimiters. */
        if(dropped!=me->seen_rx_lost){me->seen_rx_lost=dropped;protocol_overflow(&me->reader);}
        BenchCommand c=protocol_feed(&me->reader,a->value);if(c!=CMD_NONE)execute(me,c,now);measured(me,M_RX,start);break;
    }
    case LIGHT_SIG:case POSE_SIG:{
        BenchEvent const *a=(BenchEvent const *)e;
        unsigned id=e->sig==LIGHT_SIG?M_ADC:M_IMU;
        uint32_t *previous=e->sig==LIGHT_SIG?&me->previous_adc:&me->previous_imu;
        if(*previous)metric(me,id==M_ADC?M_ADC_INTERVAL:M_IMU_INTERVAL,(a->release-*previous)*1000u);
        *previous=a->release;
        metric(me,id,(a->at-a->release)*1000u);
        if(e->sig==LIGHT_SIG){me->missed_adc+=a->value;bench_light(&me->data,a->raw,a->result==0,a->at);if(was_running&&!me->data.running)summary(me,"adc_fault");}
        else{me->missed_imu+=a->value;bench_pose(&me->data,a->mg,a->result==0,a->at);if(a->result)(void)line(me,"fault=imu bus=%u ms=%lu\r\n",a->result,(unsigned long)a->at);}
        break;
    }
    case PROBE_SIG:{
        BenchEvent const *a=(BenchEvent const *)e;
        if(a->result)bench_pose(&me->data,0,false,a->at);
        (void)line(me,"probe=imu result=%u ms=%lu\r\n",a->result,(unsigned long)a->at);
        if(a->value)(void)line(me,"selftest adc=%u imu=%u button=ready bus=%u ms=%lu\r\n",me->data.light.valid,a->result==0,a->result,(unsigned long)a->at);
        break;
    }
    case PULSE_SIG:{
        /* Format the boot record on Bench's task stack, not the startup MSP
         * used by QActive_start/QHsm_init before the scheduler runs. */
        if(!me->boot_sent){me->boot_sent=true;
            (void)line(me,"project=LightBench build=%s adc=0 imu=0 button=ready store=flash uart=115200_8N1 clock=TIM14_1ms recovered=%u rejected=%lu us=%lu\r\n",
                BUILD_ID,me->data.history.count,(unsigned long)me->store.rejected,(unsigned long)measurement_us());
        }
        if(bench_expire(&me->data,now))summary(me,"time_limit");
        if(bench_button(&me->data,qpc_button(),now)){
            metric(me,M_REACTION,(now-me->data.button_changed_ms)*1000u);
            ReferencePoint p;BenchResult r=bench_mark(&me->data,now,&p);
            if(r==BENCH_OK){(void)point_store_enqueue(&me->store,p);qpc_point_marker();
                (void)line(me,"point seq=%lu series=%lu ms=%lu edge_ms=%lu raw=%u angle_cdeg=%u flags=%u light_ms=%lu pose_ms=%lu\r\n",
                    (unsigned long)p.sequence,(unsigned long)p.series,(unsigned long)p.mark_ms,(unsigned long)me->data.button_changed_ms,
                    p.raw,p.angle_cdeg,p.flags,(unsigned long)p.light_ms,(unsigned long)p.pose_ms);
            }else(void)line(me,"reply=point result=%s\r\n",result_name(r));
        }
        if(now-me->last_status>=1000){me->last_status=now;status(me,now);}
        export_step(me);flash_step(me);report_step(me);measured(me,M_LOOP,start);break;
    }
    default:return Q_SUPER(&QHsm_top);
    }
    if(was_running!=me->data.running)return me->data.running?Q_TRAN(&running):Q_TRAN(&stopped);
    return Q_HANDLED();
}
static QState stopped(BenchAO *me,QEvt const *e){
    if(e->sig==Q_ENTRY_SIG){qpc_led(false);return Q_HANDLED();}return Q_SUPER(&active);
}
static QState running(BenchAO *me,QEvt const *e){
    if(e->sig==Q_ENTRY_SIG){qpc_led(true);return Q_HANDLED();}return Q_SUPER(&active);
}
