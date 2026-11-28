/* Minimal ABI surface to compile the real FreeRTOS QP port for pool tests.
 * No scheduler or queue behavior is simulated. */
#ifndef LIGHTBENCH_QPC_ISR_FREERTOS_H
#define LIGHTBENCH_QPC_ISR_FREERTOS_H
#include <stdint.h>
#include <stddef.h>
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t StackType_t;
#define portSTACK_TYPE StackType_t
typedef void *TaskHandle_t;
typedef void *QueueHandle_t;
typedef struct {void *pxDummy1;} StaticTask_t;
typedef struct {unsigned uxDummy4[3];} StaticQueue_t;
#define configSUPPORT_STATIC_ALLOCATION 1
#define configMAX_PRIORITIES 4
#define configUSE_TICK_HOOK 1
#define configUSE_IDLE_HOOK 0
#define configCHECK_FOR_STACK_OVERFLOW 2
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define taskENTER_CRITICAL() ((void)0)
#define taskEXIT_CRITICAL() ((void)0)
#define taskDISABLE_INTERRUPTS() ((void)0)
#define taskENABLE_INTERRUPTS() ((void)0)
#define portSET_INTERRUPT_MASK_FROM_ISR() 0u
#define portCLEAR_INTERRUPT_MASK_FROM_ISR(m) ((void)(m))
#define tskIDLE_PRIORITY 0u
void vTaskStartScheduler(void);
TaskHandle_t xTaskCreateStatic(void (*)(void *),char const *,unsigned,void *,unsigned,StackType_t *,StaticTask_t *);
QueueHandle_t xQueueCreateStatic(unsigned,unsigned,uint8_t *,StaticQueue_t *);
BaseType_t xQueueSendToBack(QueueHandle_t,void const *,unsigned);
BaseType_t xQueueSendToFront(QueueHandle_t,void const *,unsigned);
BaseType_t xQueueReceive(QueueHandle_t,void *,unsigned);
BaseType_t xQueueSendToBackFromISR(QueueHandle_t,void const *,BaseType_t *);
void vTaskSuspendAll(void);
BaseType_t xTaskResumeAll(void);
#endif
