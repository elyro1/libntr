#include <stddef.h>
#include <SDL2/SDL.h>
#include <simulator/queue.h>

// Several threads write to the PXI queues.
static SDL_SpinLock queueLock;

void* SIM_queue_read(SIM_queue_t *queue) {
    void* handle = NULL;
    SDL_AtomicLock(&queueLock);
    if (queue->tail != queue->head) {
        handle = queue->data[queue->tail];
        queue->data[queue->tail] = NULL;
        queue->tail = (queue->tail + 1) % queue->size;
    }
    SDL_AtomicUnlock(&queueLock);
    return handle;
}

int SIM_queue_write(SIM_queue_t *queue, void* handle) {
    int result = -1;
    SDL_AtomicLock(&queueLock);
    if (((queue->head + 1) % queue->size) != queue->tail) {
        queue->data[queue->head] = handle;
        queue->head = (queue->head + 1) % queue->size;
        result = 0;
    }
    SDL_AtomicUnlock(&queueLock);
    return result;
}
