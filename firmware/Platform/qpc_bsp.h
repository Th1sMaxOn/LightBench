#ifndef LIGHTBENCH_QPC_BSP_H
#define LIGHTBENCH_QPC_BSP_H
#include <stdint.h>
#include <stdbool.h>
#include "point_store.h"
void qpc_board_init(void);
uint32_t qpc_ms(void);
bool qpc_button(void);
void qpc_led(bool on);
void qpc_point_marker(void);
void qpc_imu_marker(bool on);
void qpc_adc_start(void);
void qpc_adc_cancel(void);
void qpc_uart_enable_tx(void);
void qpc_uart_put(uint8_t byte);
void qpc_bus_step_after_us(unsigned us,uint16_t generation);
void qpc_bus_cancel_step(void);
unsigned qpc_i2c_flags(void);
uint8_t qpc_i2c_rx(void);
void qpc_i2c_apply(unsigned action,uint8_t address,uint8_t byte,uint8_t count);
PointFlash qpc_flash_reader(void);
bool qpc_flash_begin(PointStoreWork const *);
/* 0 busy,1 verified,-1 error; single flag check, no wait. */
int qpc_flash_poll(PointStoreWork const *);
void qpc_flash_abort(void);
typedef struct { char const *name;uint32_t runtime,free_stack,priority; } QpcTaskInfo;
unsigned qpc_task_snapshot(QpcTaskInfo out[4],uint32_t *total);
unsigned qpc_queue_peak(unsigned index);
extern volatile uint32_t qpc_tick_n,qpc_tick_sum,qpc_tick_max;
/* Instrumentation counters are the only ISR/task shared writable data. */
extern volatile uint32_t qpc_rx_lost, qpc_adc_lost;
#endif
