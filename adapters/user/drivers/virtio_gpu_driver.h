#ifndef _ADAPTERS_USER_DRIVERS_VIRTIO_GPU_DRIVER_H_
#define _ADAPTERS_USER_DRIVERS_VIRTIO_GPU_DRIVER_H_

/* The display on a machine with a virtio GPU: entry of the built-in user-mode driver that
 * draws a display of text cells on it. */
void virtio_gpu_driver_task(void);

#ifdef EXO_QUEUE_ATTACK_TEST
/* A test build's task: holds the queue of a second GPU and tries to misuse it. */
void queue_attack_task(void);
#endif

#endif /* !_ADAPTERS_USER_DRIVERS_VIRTIO_GPU_DRIVER_H_ */
