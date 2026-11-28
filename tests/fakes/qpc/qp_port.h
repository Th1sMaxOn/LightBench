/* Deterministic host harness: real QP HSM/time/pool/native-queue code,
 * no kernel/thread emulation. It verifies AO behavior, not FreeRTOS timing. */
#ifndef LIGHTBENCH_HOST_QP_PORT_H
#define LIGHTBENCH_HOST_QP_PORT_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <assert.h>
#include "qp_config.h"
#define LAB4_TICK_HZ 1000
#define Q_NORETURN _Noreturn void
#define Q_ASSERT_STATIC(e) _Static_assert(e,"QP static assertion")
#define QF_CRIT_STAT
#define QF_CRIT_ENTRY() ((void)0)
#define QF_CRIT_EXIT() ((void)0)
#define QF_CRIT_EST() ((void)0)
#define QACTIVE_EQUEUE_TYPE QEQueue
#include "qequeue.h"
#include "qmpool.h"
#include "qp.h"
#ifdef QP_IMPL
#define QACTIVE_EQUEUE_SIGNAL_(me) ((void)(me))
#define QACTIVE_EQUEUE_WAIT_(me) assert((me)->eQueue.frontEvt.e)
#define QF_EPOOL_TYPE_ QMPool
#define QF_EPOOL_INIT_(p,s,n,e) QMPool_init(&(p),(s),(n),(e))
#define QF_EPOOL_EVENT_SIZE_(p) QMPool_getBlockSize(&(p))
#define QF_EPOOL_GET_(p,e,m,id) ((e)=(QEvt *)QMPool_get(&(p),(m),(id)))
#define QF_EPOOL_PUT_(p,e,id) QMPool_put(&(p),(e),(id))
#define QF_EPOOL_USE_(p) QMPool_getUse(p)
#define QF_EPOOL_FREE_(p) ((uint16_t)(p)->nFree)
#define QF_EPOOL_MIN_(p) ((uint16_t)(p)->nMin)
#endif
#endif
