// SPDX-License-Identifier: MIT
/*
 * Minimal clean-room Android property/log shim for running the stock
 * /system/bin/6620_launcherA directly from read-only /system (p19) under
 * Buildroot's glibc without copying Sony's ramdisk libraries.
 *
 * 6620_launcherA imports only three non-glibc symbols:
 *   - property_get()
 *   - property_set()
 *   - __android_log_print()
 *
 * All properties are kept in a small process-local table (nothing is written
 * to Sony NVRAM or /data).  Installed in a private directory
 * (/usr/lib/musicos/wmt-shim) and passed exclusively via LD_LIBRARY_PATH when
 * launching 6620_launcherA.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define PROP_KEY_MAX   64
#define PROP_VALUE_MAX 92
#define PROP_SLOTS     32

struct prop_entry {
	char key[PROP_KEY_MAX];
	char val[PROP_VALUE_MAX];
};

static pthread_mutex_t g_prop_mu = PTHREAD_MUTEX_INITIALIZER;
static struct prop_entry g_props[PROP_SLOTS];
static size_t g_prop_count;

int property_get(const char *key, char *value, const char *default_value)
{
	const char *found = NULL;

	if (!value)
		return 0;
	value[0] = '\0';

	if (key && key[0]) {
		pthread_mutex_lock(&g_prop_mu);
		for (size_t i = 0; i < g_prop_count; i++) {
			if (strcmp(g_props[i].key, key) == 0) {
				found = g_props[i].val;
				break;
			}
		}
		if (found) {
			size_t n = strlen(found);
			if (n >= PROP_VALUE_MAX)
				n = PROP_VALUE_MAX - 1;
			memcpy(value, found, n);
			value[n] = '\0';
			pthread_mutex_unlock(&g_prop_mu);
			return (int)n;
		}
		pthread_mutex_unlock(&g_prop_mu);
	}

	if (default_value) {
		size_t n = strlen(default_value);
		if (n >= PROP_VALUE_MAX)
			n = PROP_VALUE_MAX - 1;
		memcpy(value, default_value, n);
		value[n] = '\0';
		return (int)n;
	}

	return 0;
}

int property_set(const char *key, const char *value)
{
	size_t klen, vlen;

	if (!key || !key[0] || !value)
		return -1;
	klen = strlen(key);
	vlen = strlen(value);
	if (klen >= PROP_KEY_MAX || vlen >= PROP_VALUE_MAX)
		return -1;

	pthread_mutex_lock(&g_prop_mu);
	for (size_t i = 0; i < g_prop_count; i++) {
		if (strcmp(g_props[i].key, key) == 0) {
			memcpy(g_props[i].val, value, vlen + 1);
			pthread_mutex_unlock(&g_prop_mu);
			return 0;
		}
	}
	if (g_prop_count < PROP_SLOTS) {
		memcpy(g_props[g_prop_count].key, key, klen + 1);
		memcpy(g_props[g_prop_count].val, value, vlen + 1);
		g_prop_count++;
		pthread_mutex_unlock(&g_prop_mu);
		return 0;
	}
	pthread_mutex_unlock(&g_prop_mu);
	return -1;
}

int __android_log_print(int prio, const char *tag, const char *fmt, ...)
{
	va_list ap;
	int n = 0;

	(void)prio;
	if (!fmt)
		return 0;

	if (tag && tag[0])
		n += fprintf(stderr, "[%s] ", tag);
	va_start(ap, fmt);
	n += vfprintf(stderr, fmt, ap);
	va_end(ap);
	if (fmt[0] == '\0' || fmt[strlen(fmt) - 1] != '\n')
		fputc('\n', stderr);
	fflush(stderr);
	return n;
}
