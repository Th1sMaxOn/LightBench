#include "qpc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static QF_MPOOL_EL(QEvt) storage[4];
_Noreturn void Q_onError(char const *m,int_t id){fprintf(stderr,"QP invariant %s:%d\n",m,id);abort();}

static void check_pool_recycle(void) {
    QMPool p;QMPool_init(&p,storage,sizeof(storage),sizeof(QEvt));
    for(unsigned i=0;i<1000;++i){
        void *a=QMPool_getFromISR(&p,0,0);assert(a);((void **)a)[0]=(void *)1;((void **)a)[1]=(void *)2;
        QMPool_putFromISR(&p,a,0);
        void *b=QMPool_get(&p,0,0);assert(b);((void **)b)[0]=(void *)3;((void **)b)[1]=(void *)4;
        QMPool_put(&p,b,0);
    }
    assert(p.nFree==p.nTot);puts("QP FreeRTOS port:1000 mixed ISR/task pool recycle iterations passed");
}

typedef struct {
    QEvt super;
    uint32_t sequence;
    uintptr_t payload;
} TestEvent;

enum { QUEUE_SIZE = 8, POOL_SIZE = 32, BATCH = 12, ROUNDS = 5000 };
typedef struct {
    StaticQueue_t *state;
    QEvtPtr events[QUEUE_SIZE];
    unsigned read_index;
} FakeQueue;

static BaseType_t push(FakeQueue *queue, void const *item) {
    unsigned count = queue->state->uxDummy4[0];
    if (count == QUEUE_SIZE) return 0;
    memcpy(&queue->events[(queue->read_index + count) % QUEUE_SIZE], item, sizeof(QEvtPtr));
    queue->state->uxDummy4[0] = count + 1;
    return pdPASS;
}

BaseType_t xQueueSendToBack(QueueHandle_t handle, void const *item, unsigned timeout) {
    assert(timeout == 0);
    return push(handle, item);
}

BaseType_t xQueueSendToBackFromISR(QueueHandle_t handle, void const *item, BaseType_t *wake) {
    *wake = pdPASS;
    return push(handle, item);
}

BaseType_t xQueueReceive(QueueHandle_t handle, void *item, unsigned timeout) {
    FakeQueue *queue = handle;
    assert(timeout == portMAX_DELAY);
    assert(queue->state->uxDummy4[0] > 0);
    memcpy(item, &queue->events[queue->read_index], sizeof(QEvtPtr));
    queue->read_index = (queue->read_index + 1) % QUEUE_SIZE;
    --queue->state->uxDummy4[0];
    return pdPASS;
}

static void attach_queue(QActive *active, FakeQueue *queue) {
    active->eQueue = queue;
    queue->state = &active->osObject.queue;
    queue->state->uxDummy4[1] = QUEUE_SIZE;
}

static void check_isr_to_task_handoff(void) {
    static QF_MPOOL_EL(TestEvent) pool[POOL_SIZE];
    QActive light = {0}, bench = {0};
    FakeQueue input = {0}, replies = {0};
    QF_init();
    QF_poolInit(pool, sizeof(pool), sizeof(TestEvent));
    assert(QF_getPoolFree(1) == POOL_SIZE);
    attach_queue(&light, &input);
    attach_queue(&bench, &replies);

    unsigned accepted = 0, rejected = 0, reply_rejected = 0;
    for (unsigned round = 0; round < ROUNDS; ++round) {
        /* Leave replies queued while the ISR submits a burst. */
        unsigned count = 0;
        for (unsigned i = 0; i < BATCH; ++i) {
            BaseType_t wake = 0;
            TestEvent *e;
            Q_NEW_X_FROM_ISR(e, TestEvent, 8, Q_USER_SIG);
            assert(e);
            e->sequence = round * BATCH + i;
            e->payload = i;
            if (QACTIVE_POST_X_FROM_ISR(&light, &e->super, 2, &wake, 0)) {
                ++accepted;
                ++count;
            } else {
                ++rejected;
            }
        }
        assert(count == QUEUE_SIZE - 2);
        for (unsigned i = 0; i < count; ++i) {
            QEvt const *event = QActive_get_(&light);
            TestEvent const *sample = (TestEvent const *)event;
            assert(sample->sequence == round * BATCH + i);
            assert(sample->payload == i);
            TestEvent *reply = Q_NEW(TestEvent, Q_USER_SIG);
            reply->sequence = sample->sequence;
            reply->payload = sample->payload;
            if (!QACTIVE_POST_X(&bench, &reply->super, 1, &light)) ++reply_rejected;
            QF_gc(event);
        }
        unsigned pending = replies.state->uxDummy4[0];
        unsigned keep = (round % 2 == 0) ? 2 : 0;
        while (pending > keep) {
            QEvt const *reply = QActive_get_(&bench);
            TestEvent const *result = (TestEvent const *)reply;
            assert(result->sequence < (round + 1) * BATCH);
            assert(result->payload == result->sequence % BATCH);
            QF_gc(reply);
            --pending;
        }
        assert(QF_getPoolFree(1) == POOL_SIZE - keep);
    }
    assert(accepted == 30000 && rejected == 30000 && reply_rejected == 2500);
    assert(QF_getPoolFree(1) == POOL_SIZE);
    printf("QP FreeRTOS port: %u ISR posts, %u ISR margin rejects, %u task margin rejects, all blocks returned\n",
           accepted, rejected, reply_rejected);
}

int main(void) {
    check_pool_recycle();
    check_isr_to_task_handoff();
}
