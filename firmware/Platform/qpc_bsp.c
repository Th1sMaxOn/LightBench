#include "ao.h"
#include "qpc_bsp.h"
#include "main.h"
#include "measurement.h"
#include "text_format.h"
#include "rtos.h"
#include "imu_async.h"
#include "stm32c0xx_ll_adc.h"
#include <string.h>

static bool running;
static StaticTask_t idle_control;
static StackType_t idle_stack[configMINIMAL_STACK_SIZE];
volatile uint32_t qpc_rx_lost,qpc_adc_lost;
volatile uint32_t qpc_tick_n,qpc_tick_sum,qpc_tick_max;
static unsigned queue_peaks[3];
static BusRxEvent * volatile bus_receive;
#ifdef LAB5_TRACE_QUEUE
static volatile uint32_t diag_send_n,diag_get_n,diag_sent,diag_got;
void qpc_queue_diag(QActive const *a,QEvt const *e,bool sending) {
    if(a!=AO_Bench)return;
    if(sending){++diag_send_n;diag_sent=(uintptr_t)e;}
    else{++diag_get_n;diag_got=(uintptr_t)e;}
}
#endif
static QEvt const tx_ready=QEVT_INITIALIZER(TX_READY_SIG);
void _init(void) {}
uint32_t qpc_ms(void) { return measurement_ms(); }
uint64_t rtos_time64(void) { return (uint64_t)measurement_ms()*1000u; }
void vApplicationGetIdleTaskMemory(StaticTask_t **c,StackType_t **s,uint32_t *n) {
    *c=&idle_control;*s=idle_stack;*n=Q_DIM(idle_stack);
}
static _Noreturn void fatal(char const *kind,char const *module,int id) {
    __disable_irq();char text[112];
#ifdef LAB5_TRACE_QUEUE
    /* Preserve the first failure for diagnosis even if a virtual IRQ was
     * already pending. This applies only to the separate fatal diagnostic. */
    SysTick->CTRL&=~SysTick_CTRL_TICKINT_Msk;
    NVIC->ICER[0]=UINT32_MAX;
    SCB->ICSR=SCB_ICSR_PENDSVCLR_Msk|SCB_ICSR_PENDSTCLR_Msk;
    __DSB();__ISB();
#endif
    int n=lb_snprintf(text,sizeof(text),"FATAL kind=%s detail=%s value=%d ms=%lu task=%s\r\n",kind,module,id,(unsigned long)qpc_ms(),running?pcTaskGetName(0):"startup");
    for(int i=0;i<n&&i<(int)sizeof(text);++i) {
        while(!(USART2->ISR&USART_ISR_TXE_TXFNF)){}
        USART2->TDR=(uint8_t)text[i];
    }
#ifdef LAB5_TRACE_QUEUE
    n=lb_snprintf(text,sizeof(text),"QDBG send=%lu get=%lu sent=%08lx got=%08lx len=%lu item=%lu wait=%lu\r\n",
        (unsigned long)diag_send_n,(unsigned long)diag_get_n,(unsigned long)diag_sent,(unsigned long)diag_got,
        (unsigned long)AO_Bench->osObject.queue.uxDummy4[1],(unsigned long)AO_Bench->osObject.queue.uxDummy4[2],
        (unsigned long)AO_Bench->osObject.queue.uxDummy4[0]);
    for(int i=0;i<n&&i<(int)sizeof(text);++i){while(!(USART2->ISR&USART_ISR_TXE_TXFNF)){}USART2->TDR=(uint8_t)text[i];}
#endif
    for(;;){}
}
_Noreturn void Q_onError(char const *module,int_t id) { fatal("qp",module,id); }
void rtos_assert(char const *file,int line) { (void)file;fatal("assert","kernel",line); }
void vApplicationStackOverflowHook(TaskHandle_t t,char *name) { (void)t;fatal("stack",name,0); }
void rtos_trace(void *task) {
    if(!running)return;
    unsigned code=task==(void *)AO_Bench->thread?1u:task==(void *)AO_Light->thread?2u:task==(void *)AO_Pose->thread?3u:0u;
    GPIOC->BSRR=(((3u^code)<<6)<<16)|(code<<6);
}
void rtos_tick(void) {
    if(!running)return;
    extern void xPortSysTickHandler(void);
    uint32_t start=measurement_us();
    GPIOB->BSRR=1u<<4;xPortSysTickHandler();GPIOB->BSRR=1u<<(4+16);
    uint32_t dt=measurement_us()-start;++qpc_tick_n;qpc_tick_sum+=dt;if(dt>qpc_tick_max)qpc_tick_max=dt;
}
void vApplicationTickHook(void) {
    BaseType_t wake=pdFALSE;
    QTIMEEVT_TICK_FROM_ISR(0,&wake,0);
    portYIELD_FROM_ISR(wake);
}
void QF_onStartup(void) {
    running=true;
    USART2->ICR=USART_ICR_ORECF|USART_ICR_FECF|USART_ICR_NECF|USART_ICR_PECF;
    USART2->CR3|=USART_CR3_EIE;
    USART2->CR1|=USART_CR1_RXNEIE_RXFNEIE|USART_CR1_PEIE;
    HAL_NVIC_SetPriority(USART2_IRQn,3,0);HAL_NVIC_EnableIRQ(USART2_IRQn);
    HAL_NVIC_SetPriority(ADC1_IRQn,3,0);HAL_NVIC_EnableIRQ(ADC1_IRQn);
    HAL_NVIC_SetPriority(TIM16_IRQn,3,0);HAL_NVIC_EnableIRQ(TIM16_IRQn);
    HAL_NVIC_SetPriority(TIM17_IRQn,3,0);HAL_NVIC_EnableIRQ(TIM17_IRQn);
    HAL_NVIC_SetPriority(I2C1_IRQn,3,0);HAL_NVIC_EnableIRQ(I2C1_IRQn);
}
void QF_onCleanup(void) {}
/* Used only before QF_run: bounded ready/calibration waits. */
static bool adc_wait_clear(uint32_t mask) {
    uint32_t start=qpc_ms();
    while(ADC1->CR&mask)if(qpc_ms()-start>2)return false;
    return true;
}
void qpc_board_init(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();__HAL_RCC_GPIOB_CLK_ENABLE();__HAL_RCC_GPIOC_CLK_ENABLE();
    /* Fixed product/measurement pins; preserve UART PA2/PA3 and I2C PB8/PB9.
     * The template PC13/EXTI user button is not part of LightBench. */
    uint32_t pa_mask=(3u<<0)|(3u<<2)|(3u<<8)|(3u<<10)|(3u<<12);
    GPIOA->MODER=(GPIOA->MODER&~pa_mask)|(3u<<0)|(1u<<8)|(1u<<10)|(1u<<12);
    GPIOA->PUPDR=(GPIOA->PUPDR&~pa_mask)|(2u<<2);
    GPIOA->OTYPER&=~(GPIO_PIN_4|GPIO_PIN_5|GPIO_PIN_6);
    GPIOA->BSRR=(GPIO_PIN_4|GPIO_PIN_5|GPIO_PIN_6)<<16;
    uint32_t pb_mask=(3u<<0)|(3u<<2)|(3u<<6)|(3u<<8);
    GPIOB->MODER=(GPIOB->MODER&~pb_mask)|(1u<<0)|(1u<<2)|(1u<<6)|(1u<<8);
    GPIOB->PUPDR&=~pb_mask;GPIOB->OTYPER&=~(GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_3|GPIO_PIN_4);
    GPIOB->BSRR=(GPIO_PIN_0|GPIO_PIN_1|GPIO_PIN_3|GPIO_PIN_4)<<16;
    uint32_t pc_mask=(3u<<12)|(3u<<14);
    GPIOC->MODER=(GPIOC->MODER&~pc_mask)|(1u<<12)|(1u<<14);
    GPIOC->PUPDR&=~pc_mask;GPIOC->OTYPER&=~(GPIO_PIN_6|GPIO_PIN_7);
    /* Fixed USART2/PA2/PA3 1152008N1. No HAL transfer state is shared
     * between the Console owner and interrupts. */
    GPIOA->MODER=(GPIOA->MODER&~((3u<<4)|(3u<<6)))|(2u<<4)|(2u<<6);
    GPIOA->PUPDR&=~((3u<<4)|(3u<<6));GPIOA->OTYPER&=~(GPIO_PIN_2|GPIO_PIN_3);
    GPIOA->AFR[0]=(GPIOA->AFR[0]&~((15u<<8)|(15u<<12)))|(1u<<8)|(1u<<12);
    __HAL_RCC_USART2_CLK_ENABLE();
    USART2->CR1=0;USART2->CR2=0;USART2->CR3=0;USART2->PRESC=0;
    USART2->BRR=(SystemCoreClock+57600u)/115200u;
    USART2->CR1=USART_CR1_TE|USART_CR1_RE|USART_CR1_UE;
    __HAL_RCC_ADC_CLK_ENABLE();
    /* Fixed PA0 configuration, equivalent to the Lab4 HAL settings. ST LL
     * helpers come from the existing CubeC0 vendor library. Startup-only
     * waits are bounded; no AO RTC handler calls them. */
    LL_ADC_EnableInternalRegulator(ADC1);
    HAL_Delay(1);
    ADC1->CFGR1=ADC_OVR_DATA_OVERWRITTEN;
    ADC1->CFGR2=ADC_CLOCK_SYNC_PCLK_DIV2|ADC_TRIGGER_FREQ_LOW;
    LL_ADC_SetSamplingTimeCommonChannels(ADC1,LL_ADC_SAMPLINGTIME_COMMON_1,LL_ADC_SAMPLINGTIME_160CYCLES_5);
    LL_ADC_SetSamplingTimeCommonChannels(ADC1,LL_ADC_SAMPLINGTIME_COMMON_2,LL_ADC_SAMPLINGTIME_160CYCLES_5);
    LL_ADC_REG_SetSequencerConfigurable(ADC1,LL_ADC_REG_SEQ_FIXED);
    LL_ADC_REG_SetSequencerChannels(ADC1,LL_ADC_CHANNEL_0);
    uint32_t sum=0;
    for(unsigned n=0;n<8;++n){
        LL_ADC_StartCalibration(ADC1);
        if(!adc_wait_clear(ADC_CR_ADCAL))goto adc_unavailable;
        sum+=LL_ADC_GetCalibrationFactor(ADC1);
    }
    LL_ADC_Enable(ADC1);LL_ADC_SetCalibrationFactor(ADC1,sum/8);LL_ADC_Disable(ADC1);
    if(!adc_wait_clear(ADC_CR_ADEN))goto adc_unavailable;
    LL_ADC_ClearFlag_ADRDY(ADC1);LL_ADC_Enable(ADC1);
    {uint32_t started=qpc_ms();while(!LL_ADC_IsActiveFlag_ADRDY(ADC1)){
        if(!LL_ADC_IsEnabled(ADC1))LL_ADC_Enable(ADC1);
        if(qpc_ms()-started>2)goto adc_unavailable;
    }}
adc_unavailable:
    ADC1->IER=0;
    __HAL_RCC_TIM16_CLK_ENABLE();TIM16->PSC=47;TIM16->CR1=TIM_CR1_OPM|TIM_CR1_URS;TIM16->DIER=TIM_DIER_UIE;
    __HAL_RCC_TIM17_CLK_ENABLE();TIM17->PSC=47;TIM17->ARR=99;TIM17->CR1=TIM_CR1_URS;TIM17->EGR=1;TIM17->SR=0;TIM17->DIER=0;TIM17->CR1|=TIM_CR1_CEN;
}
bool qpc_button(void) { return (GPIOA->IDR&GPIO_PIN_1)!=0; }
void qpc_led(bool on) { GPIOA->BSRR=on?GPIO_PIN_5:(GPIO_PIN_5<<16); }
void qpc_point_marker(void) { GPIOB->BSRR=(GPIOB->ODR&GPIO_PIN_0)?GPIO_PIN_0<<16:GPIO_PIN_0; }
void qpc_imu_marker(bool on) { GPIOB->BSRR=on?GPIO_PIN_1:(GPIO_PIN_1<<16); }
void qpc_adc_start(void) {
    GPIOA->BSRR=GPIO_PIN_4;
    ADC1->ISR=ADC_ISR_EOC|ADC_ISR_EOS|ADC_ISR_OVR;
    ADC1->IER=ADC_IER_EOCIE|ADC_IER_OVRIE;
    ADC1->CR|=ADC_CR_ADSTART;
}
void qpc_adc_cancel(void) {
    ADC1->IER=0;
    if(ADC1->CR&ADC_CR_ADSTART)ADC1->CR|=ADC_CR_ADSTP;
    ADC1->ISR=ADC_ISR_EOC|ADC_ISR_EOS|ADC_ISR_OVR;
    HAL_NVIC_ClearPendingIRQ(ADC1_IRQn);
    GPIOA->BSRR=GPIO_PIN_4<<16;
}
void ADC1_IRQHandler(void) {
    BaseType_t wake=pdFALSE;
    uint32_t flags=ADC1->ISR;
    if(flags&(ADC_ISR_EOC|ADC_ISR_OVR)) {
        uint16_t raw=(uint16_t)ADC1->DR;
        ADC1->IER=0;ADC1->ISR=ADC_ISR_EOC|ADC_ISR_EOS|ADC_ISR_OVR;
        BenchEvent *e;
        Q_NEW_X_FROM_ISR(e,BenchEvent,2,ADC_DONE_SIG);
        if(e){e->raw=raw;e->at=qpc_ms();e->result=(flags&ADC_ISR_OVR)?1:0;
            if(!QACTIVE_POST_X_FROM_ISR(AO_Light,&e->super,0,&wake,0))++qpc_adc_lost;
        }else ++qpc_adc_lost;
    }
    portYIELD_FROM_ISR(wake);
}
void qpc_uart_enable_tx(void) {
    /* One byte occupies86.81us at1152008N1. Event-driven100us guard avoids
     * re-enabling a still-asserted TXE in the simulator's UART model. */
    TIM17->DIER=0;TIM17->CNT=0;TIM17->SR=0;
    HAL_NVIC_ClearPendingIRQ(TIM17_IRQn);TIM17->DIER=TIM_DIER_UIE;
}
void qpc_uart_put(uint8_t byte) { USART2->TDR=byte; }
void qpc_uart_isr(void) {
    BaseType_t wake=pdFALSE;
    uint32_t flags=USART2->ISR;
    uint32_t errors=flags&(USART_ISR_ORE|USART_ISR_FE|USART_ISR_NE|USART_ISR_PE);
    if(errors)USART2->ICR=USART_ICR_ORECF|USART_ICR_FECF|USART_ICR_NECF|USART_ICR_PECF;
    if((flags&USART_ISR_RXNE_RXFNE)||errors) {
        BenchEvent *e;uint8_t ch=(flags&USART_ISR_RXNE_RXFNE)?(uint8_t)USART2->RDR:0;
        Q_NEW_X_FROM_ISR(e,BenchEvent,4,RX_SIG);
        if(e){e->value=ch;e->result=errors?1:0;e->at=qpc_ms();
            e->release=qpc_rx_lost; /* RX uses this field for the drop count at byte arrival. */
            if(!QACTIVE_POST_X_FROM_ISR(AO_Bench,&e->super,2,&wake,0))++qpc_rx_lost;
        }else ++qpc_rx_lost;
    }
    portYIELD_FROM_ISR(wake);
}
void TIM17_IRQHandler(void) {
    TIM17->DIER=0;TIM17->SR=0;BaseType_t wake=pdFALSE;
    QACTIVE_POST_FROM_ISR(AO_Bench,&tx_ready,&wake,0);portYIELD_FROM_ISR(wake);
}
void qpc_bus_step_after_us(unsigned us,uint16_t generation) {
    /* UG reloads the prescaler but must not become a BUS_STEP interrupt.
     * Mask the peripheral request and clear its pending latch before arming. */
    TIM16->DIER=0;
    TIM16->CR1&=~TIM_CR1_CEN;TIM16->ARR=us-1u;TIM16->CNT=0;TIM16->EGR=1;TIM16->SR=0;
    TIM16->CCR1=generation;
    HAL_NVIC_ClearPendingIRQ(TIM16_IRQn);TIM16->DIER=TIM_DIER_UIE;
    TIM16->CR1|=TIM_CR1_CEN;
}
void qpc_bus_cancel_step(void) { TIM16->CR1&=~TIM_CR1_CEN;TIM16->SR=0;HAL_NVIC_ClearPendingIRQ(TIM16_IRQn); }
void TIM16_IRQHandler(void) {
    TIM16->SR=0;BaseType_t wake=pdFALSE;
    GPIOB->BSRR=(GPIOB->ODR&GPIO_PIN_3)?GPIO_PIN_3<<16:GPIO_PIN_3;
    BenchEvent *e=Q_NEW_FROM_ISR(BenchEvent,BUS_STEP_SIG);
    e->raw=(uint16_t)TIM16->CCR1;
    QACTIVE_POST_FROM_ISR(AO_Pose,&e->super,&wake,0);portYIELD_FROM_ISR(wake);
}
unsigned qpc_i2c_flags(void) {
    uint32_t f=I2C1->ISR;
    return ((f&I2C_ISR_BUSY)?IO_BUSY:0)|((f&I2C_ISR_TXIS)?IO_TX:0)|
        ((f&I2C_ISR_STOPF)?IO_STOP:0)|
        ((f&I2C_ISR_NACKF)?IO_NACK:0)|((f&(I2C_ISR_BERR|I2C_ISR_ARLO|I2C_ISR_OVR))?IO_ERROR:0);
}
uint8_t qpc_i2c_rx(void) { return (uint8_t)I2C1->RXDR; }
void I2C1_IRQHandler(void) {
    BaseType_t wake=pdFALSE;
    if(I2C1->ISR&I2C_ISR_RXNE){
        uint8_t byte=(uint8_t)I2C1->RXDR;
        BusRxEvent *e=bus_receive;
        if(e){
            e->data[e->received++]=byte;
            if(e->received==e->count){
                I2C1->CR1&=~I2C_CR1_RXIE;bus_receive=0;e->at=qpc_ms();
                (void)QACTIVE_POST_X_FROM_ISR(AO_Pose,&e->super,0,&wake,0);
            }
        }else I2C1->CR1&=~I2C_CR1_RXIE;
    }
    portYIELD_FROM_ISR(wake);
}
void qpc_i2c_apply(unsigned action,uint8_t address,uint8_t byte,uint8_t count) {
    switch(action) {
    case IO_START_TX:case IO_START_RX:
        if(action==IO_START_RX){
            BusRxEvent *e=Q_NEW_X(BusRxEvent,2,BUS_RX_SIG);
            if(!e)return; /* The existing transaction deadline reports failure. */
            e->count=count;e->received=0;e->generation=(uint16_t)TIM16->CCR1;
            bus_receive=e;I2C1->CR1|=I2C_CR1_RXIE;
        }
        I2C1->ICR=I2C_ICR_STOPCF|I2C_ICR_NACKCF|I2C_ICR_BERRCF|I2C_ICR_ARLOCF|I2C_ICR_OVRCF;
        I2C1->CR2=((uint32_t)address<<1)|I2C_CR2_AUTOEND|I2C_CR2_START|((uint32_t)count<<16)|
            (action==IO_START_RX?I2C_CR2_RD_WRN:0);break;
    case IO_WRITE:I2C1->TXDR=byte;break;
    case IO_ABORT:
        if(!(I2C1->ISR&I2C_ISR_ARLO))I2C1->CR2|=I2C_CR2_STOP;
        I2C1->CR1&=~I2C_CR1_PE;I2C1->CR2=0;I2C1->CR1|=I2C_CR1_PE;
        /* fall through */
    case IO_FINISH:
        taskENTER_CRITICAL();
        I2C1->CR1&=~I2C_CR1_RXIE;
        if(bus_receive){QF_gc(&bus_receive->super);bus_receive=0;}
        taskEXIT_CRITICAL();
        I2C1->ICR=I2C_ICR_STOPCF|I2C_ICR_NACKCF|I2C_ICR_BERRCF|I2C_ICR_ARLOCF|I2C_ICR_OVRCF;
        I2C1->CR2=0;break;
    default:break;
    }
}
static void flash_read(void *ctx,unsigned offset,void *out,unsigned n) {
    (void)ctx;volatile uint8_t const *p=(volatile uint8_t const *)(0x08007000u+offset);
    for(unsigned i=0;i<n;++i)((uint8_t *)out)[i]=p[i];
}
PointFlash qpc_flash_reader(void) { return (PointFlash){.read=flash_read}; }
bool qpc_flash_begin(PointStoreWork const *w) {
    if(FLASH->SR&(FLASH_SR_BSY1|FLASH_SR_CFGBSY))return false;
    if(w->offset>=4096)return false;
    if(FLASH->CR&FLASH_CR_LOCK){FLASH->KEYR=FLASH_KEY1;FLASH->KEYR=FLASH_KEY2;}
    if(FLASH->CR&FLASH_CR_LOCK)return false;
    FLASH->SR=FLASH_FLAG_SR_ERROR|FLASH_SR_EOP;
    GPIOA->BSRR=GPIO_PIN_6;
    if(w->erase){
        uint32_t cr=FLASH->CR&~(FLASH_CR_PNB|FLASH_CR_PG);
        FLASH->CR=cr|FLASH_CR_PER|FLASH_CR_STRT|((14u+w->offset/2048u)<<FLASH_CR_PNB_Pos);
    }else{
        uint32_t word[2];memcpy(word,w->bytes,8);
        FLASH->CR=(FLASH->CR&~FLASH_CR_PER)|FLASH_CR_PG;
        uint32_t mask=__get_PRIMASK();__disable_irq();
        volatile uint32_t *p=(volatile uint32_t *)(0x08007000u+w->offset);
        p[0]=word[0];__ISB();p[1]=word[1];
        if(!mask)__enable_irq();
    }
    return true;
}
void qpc_flash_abort(void) {
    FLASH->CR=(FLASH->CR&~(FLASH_CR_PER|FLASH_CR_PG))|FLASH_CR_LOCK;
    GPIOA->BSRR=GPIO_PIN_6<<16;
}
int qpc_flash_poll(PointStoreWork const *w) {
    uint32_t sr=FLASH->SR;
    if(sr&(FLASH_SR_BSY1|FLASH_SR_CFGBSY))return 0;
    bool ok=(sr&FLASH_FLAG_SR_ERROR)==0;
    qpc_flash_abort();
    if(ok&&w->erase){
        volatile uint32_t const *p=(volatile uint32_t const *)(0x08007000u+(w->offset/2048u)*2048u);
        for(unsigned i=0;i<512;++i)if(p[i]!=UINT32_MAX){ok=false;break;}
    }else if(ok){uint8_t b[8];flash_read(0,w->offset,b,8);ok=memcmp(b,w->bytes,8)==0;}
    return ok?1:-1;
}
unsigned qpc_task_snapshot(QpcTaskInfo out[4],uint32_t *total) {
    TaskStatus_t s[4];uint64_t time;
    unsigned n=uxTaskGetSystemState(s,4,&time);*total=(uint32_t)time;
    for(unsigned i=0;i<n;++i)out[i]=(QpcTaskInfo){s[i].pcTaskName,(uint32_t)s[i].ulRunTimeCounter,
        s[i].usStackHighWaterMark*4u,s[i].uxCurrentPriority};
    return n;
}
void qpc_queue_observe(void *queue,unsigned used) {
    QActive const *a[3]={AO_Bench,AO_Light,AO_Pose};
    for(unsigned i=0;i<3;++i)if(queue==(void *)a[i]->eQueue&&used>queue_peaks[i])queue_peaks[i]=used;
}
unsigned qpc_queue_peak(unsigned index) {return index<3?queue_peaks[index]:0;}
