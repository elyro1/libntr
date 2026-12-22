#include <nitro/os.h>
#include <nitro/os/common/message.h>

#ifdef SDK_PORT
#include <SDL2/SDL.h>

// Threads really run in parallel here and OS_DisableInterrupts does nothing. Without a lock, usedCount loses
// updates, which repeats or drops messages.
static SDL_SpinLock queueLock;

static OSIntrMode LockQueues (void)
{
    SDL_AtomicLock(&queueLock);
    return 0;
}

static void UnlockQueues (OSIntrMode enabled)
{
    (void)enabled;
    SDL_AtomicUnlock(&queueLock);
}

static void WaitForQueue (OSThreadQueue * queue)
{
    UnlockQueues(0);
    OS_SleepThread(queue);
    (void)LockQueues();
}
#else
#define LockQueues()          OS_DisableInterrupts()
#define UnlockQueues(enabled) (void)OS_RestoreInterrupts(enabled)
#define WaitForQueue(queue)   OS_SleepThread(queue)
#endif

void OS_InitMessageQueue (OSMessageQueue * mq, OSMessage * msgArray, s32 msgCount)
{
    OS_InitThreadQueue(&mq->queueSend);
    OS_InitThreadQueue(&mq->queueReceive);

    mq->msgArray = msgArray;
    mq->msgCount = msgCount;
    mq->firstIndex = 0;
    mq->usedCount = 0;
    #ifdef SDK_PORT
    mq->semaphore = SDL_CreateSemaphore(0);
    #endif
}

BOOL OS_SendMessage (OSMessageQueue * mq, OSMessage msg, s32 flags)
{
    OSIntrMode enabled;
    s32 lastIndex;

    enabled = LockQueues();

    while (mq->msgCount <= mq->usedCount) {
        if (!(flags & OS_MESSAGE_BLOCK)) {
            UnlockQueues(enabled);
            return FALSE;
        } else {

            WaitForQueue(&mq->queueSend);
        }
    }

    lastIndex = (mq->firstIndex + mq->usedCount) % mq->msgCount;
    mq->msgArray[lastIndex] = msg;
    mq->usedCount++;

    OS_WakeupThread(&mq->queueReceive);
    #ifdef SDK_PORT
    SDL_SemPost(mq->semaphore);
    #endif

    UnlockQueues(enabled);
    return TRUE;
}

BOOL OS_ReceiveMessage (OSMessageQueue * mq, OSMessage * msg, s32 flags)
{
    OSIntrMode enabled;

    enabled = LockQueues();

    while (mq->usedCount == 0) {
        if (!(flags & OS_MESSAGE_BLOCK)) {
            UnlockQueues(enabled);
            return FALSE;
        } else {
            #ifdef SDK_PORT
            UnlockQueues(enabled);
            SDL_SemWaitTimeout(mq->semaphore, 1);
            enabled = LockQueues();
            #else
            WaitForQueue(&mq->queueReceive);
            #endif
        }
    }

    if (msg != NULL) {
        *msg = mq->msgArray[mq->firstIndex];
    }

    mq->firstIndex = (mq->firstIndex + 1) % mq->msgCount;
    mq->usedCount--;

    OS_WakeupThread(&mq->queueSend);

    UnlockQueues(enabled);
    return TRUE;
}

BOOL OS_JamMessage (OSMessageQueue * mq, OSMessage msg, s32 flags)
{
    OSIntrMode enabled;

    enabled = LockQueues();

    while (mq->msgCount <= mq->usedCount) {
        if (!(flags & OS_MESSAGE_BLOCK)) {
            UnlockQueues(enabled);
            return FALSE;
        } else {
            WaitForQueue(&mq->queueSend);
        }
    }

    mq->firstIndex = (mq->firstIndex + mq->msgCount - 1) % mq->msgCount;
    mq->msgArray[mq->firstIndex] = msg;
    mq->usedCount++;

    OS_WakeupThread(&mq->queueReceive);

    UnlockQueues(enabled);
    return TRUE;
}

BOOL OS_ReadMessage (OSMessageQueue * mq, OSMessage * msg, s32 flags)
{
    OSIntrMode enabled;

    enabled = LockQueues();

    while (mq->usedCount == 0) {
        if (!(flags & OS_MESSAGE_BLOCK)) {
            UnlockQueues(enabled);
            return FALSE;
        } else {
            WaitForQueue(&mq->queueReceive);
        }
    }

    if (msg != NULL) {
        *msg = mq->msgArray[mq->firstIndex];
    }

    UnlockQueues(enabled);
    return TRUE;
}
