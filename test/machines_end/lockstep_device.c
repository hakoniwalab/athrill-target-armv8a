/*
 * A device for test/machines_end.py, as a physics world that machines share: none goes on before the others are there.
 * A machine whose run is over has to leave (athrill_device_plugin_finish_v1), or the others wait for it for ever.
 */
#include "athrill_device_if.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define MACHINES_MAX 8U
#define STEP 100000U	/* clocks */
#define EXPORT __attribute__((visibility("default")))
#define PATIENCE 5	/* seconds: a test must end */

typedef struct {
	std_bool here;
	uint64 now;
} Place;

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static Place places[MACHINES_MAX];
static uint32 places_num;

static sint32 create(const AthrillDeviceCreateArgs *args, void **instance)
{
	sint32 result = -1;

	(void)args;
	(void)pthread_mutex_lock(&mutex);
	if (places_num < MACHINES_MAX) {
		places[places_num].here = TRUE;
		*instance = &places[places_num];
		places_num++;
		result = 0;
	}
	(void)pthread_mutex_unlock(&mutex);
	return result;
}

static void leave(void *instance)
{
	(void)pthread_mutex_lock(&mutex);
	((Place *)instance)->here = FALSE;
	(void)pthread_cond_broadcast(&changed);
	(void)pthread_mutex_unlock(&mutex);
}

static std_bool all_are_there(uint64 now)
{
	uint32 i;

	for (i = 0U; i < places_num; i++) {
		if (places[i].here && (places[i].now < now)) {
			return FALSE;
		}
	}
	return TRUE;
}

static sint32 tick(void *instance, uint64 now, AthrillDeviceTickResult *result)
{
	Place *me = instance;
	uint64 step = now - (now % STEP);
	sint32 error = 0;

	if (step > me->now) {
		struct timespec end;

		(void)clock_gettime(CLOCK_REALTIME, &end);
		end.tv_sec += PATIENCE;
		(void)pthread_mutex_lock(&mutex);
		me->now = step;
		(void)pthread_cond_broadcast(&changed);
		while (!all_are_there(step) && (error == 0)) {
			error = pthread_cond_timedwait(&changed, &mutex, &end);
		}
		(void)pthread_mutex_unlock(&mutex);
		if (error != 0) {
			fprintf(stderr, "LOCKSTEP: waited in vain for another machine\n");
			return -1;
		}
	}
	result->next_event_interval = STEP - (now % STEP);
	return 0;
}

static const AthrillDeviceModelOps ops = {
	.abi_major = ATHRILL_DEVICE_ABI_MAJOR,
	.abi_minor = ATHRILL_DEVICE_ABI_MINOR,
	.struct_size = sizeof(AthrillDeviceModelOps),
	.model_name = "test-lockstep",
	.model_version = "1",
	.create = create,
	.destroy = leave,
	.tick = tick,
};
static const char *const compatibles[] = { "test,lockstep" };
static const AthrillDeviceModelRegistration registrations[] = {
	{ compatibles, 1U, &ops }
};

EXPORT const AthrillDevicePlugin athrill_device_plugin_v1 = {
	ATHRILL_DEVICE_PLUGIN_MAGIC, ATHRILL_DEVICE_ABI_MAJOR, ATHRILL_DEVICE_ABI_MINOR, sizeof(AthrillDevicePlugin),
	"test-lockstep", "1", registrations, 1U
};
EXPORT const uint32 athrill_device_plugin_multi_instance_v1 = 1U;

EXPORT void athrill_device_plugin_finish_v1(const AthrillDeviceModelOps *model, void *instance)
{
	(void)model;
	leave(instance);
}
