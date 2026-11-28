#define QP_IMPL
#include "ao.h"
#include "qp_pkg.h"
#include "qpc_bsp.h"
#include "measurement.h"
#include "imu_async.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Execute actual AO handlers with QP's real HSM/queue/pool/time implementations.
 * Hardware callbacks schedule completions; host duration is not MCU evidence. */
static uint32_t now;
static uint32_t led_changed_at, adc_reported_at;
static bool button,led,tx_ready,hold_tx,adc_active,bus_pending;
static unsigned points,adc_starts;
static uint16_t bus_generation;
static unsigned io_flags,rx_at;
static uint8_t registers[128],reg,write_index;
static bool have_reg,reading,bus_stuck;
static uint8_t flash[4096];
static PointStoreWork flash_job;
static bool flash_busy;
static char output[131072];static size_t output_n;
volatile uint32_t qpc_rx_lost,qpc_adc_lost,qpc_tick_n,qpc_tick_sum,qpc_tick_max;
static QF_MPOOL_EL(BenchEvent) pool[64];
static QEvtPtr qb[24],ql[8],qp[8];
void QF_INIT_CFGCHK_(void) {}
_Noreturn void Q_onError(char const *module,int_t id){fprintf(stderr,"QP failure %s:%d at%u\n",module,id,now);abort();}
uint32_t qpc_ms(void){return now;}
uint32_t measurement_ms(void){return now;}
uint32_t measurement_us(void){return now*1000u;}
uint32_t measurement_stack(void){return 0;}
uint32_t measurement_heap(void){return 0;}
void qpc_led(bool on){if(led!=on)led_changed_at=now;led=on;}
bool qpc_button(void){return button;}
void qpc_point_marker(void){++points;}
void qpc_imu_marker(bool on){(void)on;}
void qpc_adc_start(void){adc_active=true;++adc_starts;}
void qpc_adc_cancel(void){adc_active=false;}
void qpc_uart_enable_tx(void){tx_ready=true;}
void qpc_uart_put(uint8_t b){assert(output_n+1<sizeof(output));output[output_n++]=(char)b;output[output_n]=0;}
void qpc_bus_step_after_us(unsigned us,uint16_t generation){assert(us==100);bus_pending=true;bus_generation=generation;}
void qpc_bus_cancel_step(void){bus_pending=false;}
unsigned qpc_i2c_flags(void){return bus_stuck?IO_BUSY:io_flags;}
uint8_t qpc_i2c_rx(void){uint8_t b=registers[(reg+rx_at++)&127];if(rx_at==14)io_flags=IO_STOP;return b;}
void qpc_i2c_apply(unsigned action,uint8_t address,uint8_t byte,uint8_t count){
    static unsigned remaining;
    if(action==IO_START_TX){io_flags=address==0x68?IO_TX:IO_NACK;remaining=count;have_reg=false;write_index=0;reading=false;}
    else if(action==IO_WRITE){if(!have_reg){reg=byte;have_reg=true;}else registers[(reg+write_index++)&127]=byte;if(!--remaining)io_flags=IO_STOP;}
    else if(action==IO_START_RX){
        BusRxEvent *e=Q_NEW(BusRxEvent,BUS_RX_SIG);
        e->at=now;e->generation=bus_generation;e->count=e->received=count;
        for(unsigned i=0;i<count;++i)e->data[i]=registers[(reg+i)&127];
        QACTIVE_POST(AO_Pose,&e->super,0);
        reading=true;remaining=count;rx_at=0;io_flags=IO_STOP;
    }
    else if(action==IO_READ){if(reading&&!--remaining)io_flags=IO_STOP;}
    else if(action==IO_FINISH||action==IO_ABORT)io_flags=0;
}
static void read_flash(void *c,unsigned at,void *out,unsigned n){(void)c;assert(at+n<=4096);memcpy(out,flash+at,n);}
PointFlash qpc_flash_reader(void){return (PointFlash){.read=read_flash};}
bool qpc_flash_begin(PointStoreWork const *w){assert(!flash_busy);flash_job=*w;flash_busy=true;return true;}
int qpc_flash_poll(PointStoreWork const *w){
    assert(flash_busy);assert(w->offset==flash_job.offset);flash_busy=false;
    if(w->erase)memset(flash+(w->offset/2048)*2048,255,2048);else memcpy(flash+w->offset,w->bytes,8);return 1;
}
void qpc_flash_abort(void){flash_busy=false;}
unsigned qpc_task_snapshot(QpcTaskInfo out[4],uint32_t *total){(void)out;*total=now*1000u;return 0;}
unsigned qpc_queue_peak(unsigned i){(void)i;return 0;}
static void start(QActive *a,unsigned prio,QEvtPtr *q,unsigned n){a->prio=prio;QEQueue_init(&a->eQueue,q,n);QASM_INIT(a,0,prio);}
static void drain(void){
    QActive *a[3]={AO_Pose,AO_Light,AO_Bench};
    for(unsigned budget=0;budget<10000;++budget){
        bool work=false;
        if(tx_ready&&!hold_tx){static QEvt const e=QEVT_INITIALIZER(TX_READY_SIG);tx_ready=false;QACTIVE_POST(AO_Bench,&e,0);work=true;}
        for(unsigned i=0;i<3;++i)if(a[i]->eQueue.frontEvt.e){QEvt const *e=QActive_get_(a[i]);QASM_DISPATCH(a[i],e,a[i]->prio);QF_gc(e);work=true;break;}
        if(!work)return;
    }assert(!"event dispatch did not become idle");
}
static void event(QActive *a,unsigned sig,uint16_t raw,uint8_t value){BenchEvent *e=Q_NEW(BenchEvent,sig);e->at=now;e->raw=raw;e->value=value;e->result=0;QACTIVE_POST(a,&e->super,0);}
static void advance(unsigned ms,bool good_adc){
    while(ms--){
        ++now;QTIMEEVT_TICK_X(0,0);drain();
        if(adc_active&&good_adc){adc_reported_at=now;event(AO_Light,ADC_DONE_SIG,3413,0);drain();}
        /* Bounded number of100us peripheral completions per simulated ms. */
        for(unsigned k=0;k<10&&bus_pending;++k){uint16_t g=bus_generation;bus_pending=false;event(AO_Pose,BUS_STEP_SIG,g,0);drain();}
    }
}
static void queue_rx(uint8_t byte, bool error) {
    BenchEvent *e = Q_NEW(BenchEvent, RX_SIG);
    e->at = now;
    e->release = qpc_rx_lost;
    e->value = byte;
    e->result = error;
    QACTIVE_POST(AO_Bench, &e->super, 0);
}

static void command(char const *s) {
    for (; *s; ++s) {
        queue_rx((uint8_t)*s, false);
        drain();
    }
    queue_rx('\n', false);
    drain();
}

static void bench_sample(unsigned sig, uint32_t at, uint16_t raw, bool ok, int32_t z) {
    now = at;
    BenchEvent *e = Q_NEW(BenchEvent, sig);
    e->at = e->release = at;
    e->raw = raw;
    e->result = ok ? 0 : 1;
    e->value = 0;
    e->mg[0] = e->mg[1] = 0;
    e->mg[2] = z;
    QACTIVE_POST(AO_Bench, &e->super, 0);
    drain();
}

static void check_series_and_summary(void) {
    advance(25, true);
    size_t start_log = output_n;
    command("run");
    assert(led);
    command("run");
    assert(strstr(output + start_log, "reply=run result=already_running"));

    /* Supply controlled completion timestamps independently of the release tick. */
    uint32_t origin = now;
    bench_sample(LIGHT_SIG, origin, 1000, true, 0);
    bench_sample(POSE_SIG, origin, 0, true, 1000);
    bench_sample(POSE_SIG, origin + 20, 0, false, 0);
    bench_sample(LIGHT_SIG, origin + 40, 2000, true, 0);
    bench_sample(POSE_SIG, origin + 41, 0, true, 0);
    bench_sample(LIGHT_SIG, origin + 81, 3000, true, 0);
    command("stop");
    assert(!led);
    assert(strstr(output + start_log, "summary series=2 reason=command adc_n=3 pose_n=2 angle_n=1 mean_raw=2000 min_raw=1000 max_raw=3000 mean_cdeg=0"));
    assert(strstr(output + start_log, "quality adc_fail=0 imu_fail=1 adc_gaps=1 pose_gaps=1"));

    start_log = output_n;
    command("stop");
    assert(strstr(output + start_log, "reply=stop result=not_running"));
    assert(!strstr(output + start_log, "summary "));

    start_log = output_n;
    command("run");
    assert(led);
    command("stop");
    assert(!led);
    assert(strstr(output + start_log, "summary series=3 reason=command adc_n=0 pose_n=0 angle_n=0 mean_raw=empty min_raw=0 max_raw=0 mean_cdeg=invalid"));
    assert(strstr(output + start_log, "quality adc_fail=0 imu_fail=0 adc_gaps=0 pose_gaps=0"));
    command("status");
    assert(strstr(output + start_log, "points=64 overwritten=17"));
    puts("qpc_ao: series 2/3, duplicate run/stop, independent 40/41 ms gap counting, quality and unchanged history passed");
}

static void check_uart_losses(void) {
    size_t start_log = output_n;
    ++qpc_rx_lost; /* The last byte was lost and could not become an RX event. */
    advance(1050, true);
    assert(strstr(output + start_log, "rx_lost=1 tx_lost=0"));

    start_log = output_n;
    command("run");
    assert(strstr(output + start_log, "reply=error reason=invalid_line"));
    assert(!led);
    start_log = output_n;
    command("status");
    assert(strstr(output + start_log, "rx_lost=1 tx_lost=0"));

    start_log = output_n;
    command("metrics");
    advance(25, true);
    char const *measure = strstr(output + start_log, "MEASURE ");
    assert(measure && strstr(measure, "rx_lost=1 tx_lost=0"));

    start_log = output_n;
    queue_rx('r', true);
    drain();
    command("un");
    assert(strstr(output + start_log, "reply=error reason=invalid_line"));
    assert(!led);

    hold_tx = true;
    for (unsigned i = 0; i < 10; ++i) command("status");
    hold_tx = false;
    drain();
    start_log = output_n;
    command("status");
    char const *losses = strstr(output + start_log, "rx_lost=2 tx_lost=");
    assert(losses && strtoul(losses + strlen("rx_lost=2 tx_lost="), NULL, 10) > 0);
    puts("qpc_ao: automatic status, truncated-command rejection and separate RX/TX loss reporting passed");
}

static void check_uart_loss_position(void) {
    size_t start_log = output_n;
    assert(!led);
    queue_rx('\n', false); /* Delimiter received before the next line lost its first byte. */
    ++qpc_rx_lost; /* Drop the first byte of "xrun", leaving "run" in the accepted RX events. */
    command("run");
    if (led) {
        fprintf(stderr, "qpc_ao: damaged xrun was executed: %s", output + start_log);
    }
    assert(!led);
    assert(strstr(output + start_log, "reply=error reason=invalid_line"));
    command("run");
    assert(led);
    command("stop");
    assert(!led);
    puts("qpc_ao: an older queued delimiter cannot clear a newer RX loss");
}

static void check_adc_dropout(void) {
    uint32_t min_detection = UINT32_MAX, min_recovery = UINT32_MAX;
    uint32_t max_detection = 0, max_recovery = 0;
    for (unsigned i = 0; i < 30; ++i) {
        advance(25 + i % 20, true);
        command("run");
        assert(led);
        uint32_t disconnected_at = now;
        size_t start_log = output_n;
        advance(45, false);
        assert(!led && strstr(output + start_log, "reason=adc_fault"));
        assert(strstr(output + start_log, "quality adc_fail=1 "));
        uint32_t detection = led_changed_at - disconnected_at;
        assert(detection > 0 && detection <= 22);
        if (min_detection > detection) min_detection = detection;
        if (max_detection < detection) max_detection = detection;

        uint32_t reconnected_at = now;
        while (adc_reported_at <= reconnected_at && now - reconnected_at < 22)
            advance(1, true);
        assert(adc_reported_at > reconnected_at);
        uint32_t recovery = adc_reported_at - reconnected_at;
        if (min_recovery > recovery) min_recovery = recovery;
        if (max_recovery < recovery) max_recovery = recovery;
        assert(!led); /* Acquisition recovers without restarting the series. */
    }
    printf("qpc_ao: 30 synthetic ADC dropouts, detection %u..%u ms, recovery %u..%u ms (fake clock)\n",
           min_detection, max_detection, min_recovery, max_recovery);
}

int main(void){
    memset(flash,255,sizeof(flash));registers[0x75]=0x68;registers[0x3f]=0x40;
    QF_init();QF_poolInit(pool,sizeof(pool),sizeof(BenchEvent));bench_ao_ctor();light_ao_ctor();pose_ao_ctor();
    start(AO_Bench,1,qb,24);start(AO_Light,2,ql,8);start(AO_Pose,3,qp,8);drain();advance(100,true);
    command("status");assert(strstr(output,"adc=1 raw=3413"));assert(strstr(output,"imu=1 angle_cdeg=0"));
    command("run");assert(led);button=true;advance(40,true);assert(points==1);advance(100,true);assert(points==1);button=false;advance(40,true);
    command("export");advance(30,true);assert(strstr(output,"export_end count=1 crc32="));assert(strstr(output,"persist seq=1"));
    for(unsigned n=0;n<80;++n){button=true;advance(40,true);button=false;advance(40,true);}
    assert(points==81);command("export");advance(100,true);
    assert(strstr(output,"export_begin count=64 overwritten=17"));
    assert(strstr(output,"export_end count=64 crc32="));
    command("imuaddr 0x69");advance(1100,true);command("status");assert(strstr(output,"fault=imu bus=1"));assert(led);
    uint16_t cancelled_generation=bus_generation;
    command("imuaddr 0x68");event(AO_Pose,BUS_STEP_SIG,cancelled_generation,0);drain();
    BusRxEvent *late=Q_NEW(BusRxEvent,BUS_RX_SIG);
    late->generation=cancelled_generation;late->at=now;late->count=late->received=14;
    memset(late->data,0,sizeof(late->data));QACTIVE_POST(AO_Pose,&late->super,0);drain();
    assert(bus_pending);advance(100,true);command("status");assert(strstr(output,"probe=imu result=0"));
    /* Late Done after an actual driver timeout must not complete a new probe. */
    for(unsigned repetition=0;repetition<30;++repetition){
        size_t start_log=output_n;bus_stuck=true;advance(25,true);
        uint16_t expired_generation=bus_generation;advance(25,true);
        assert(strstr(output+start_log,"fault=imu bus=2"));assert(!bus_pending);
        bus_stuck=false;command("imuaddr 0x68");assert(bus_pending);
        event(AO_Pose,BUS_STEP_SIG,expired_generation,0);drain();
        BusRxEvent *expired=Q_NEW(BusRxEvent,BUS_RX_SIG);
        expired->generation=expired_generation;expired->at=now;expired->count=expired->received=14;
        memset(expired->data,0,sizeof(expired->data));QACTIVE_POST(AO_Pose,&expired->super,0);drain();
        assert(bus_pending);advance(100,true);size_t at=output_n;command("status");
        assert(strstr(output+at,"imu=1 angle_cdeg=0"));
    }
    printf("qpc_ao:30 driver timeouts, late BUS_STEP/BUS_RX ignored in next operation, recovery valid\n");
    unsigned before=adc_starts;advance(40,false);assert(adc_starts>before);assert(!led);assert(strstr(output,"reason=adc_fault"));
    command("QSTAT");command("TASKS");assert(strstr(output,"QSTAT ms="));
    check_series_and_summary();
    check_uart_losses();
    check_uart_loss_position();
    check_adc_dropout();
    assert(QF_getPoolFree(1)==64);
    printf("qpc_ao: real QP HSM handlers, ADC/MPU events, run/button/hold/export/CRC journal, NACK/recovery and ADC-fault stop passed; points=%u adc_starts=%u pool_free=%u\n",points,adc_starts,QF_getPoolFree(1));
    return 0;
}
