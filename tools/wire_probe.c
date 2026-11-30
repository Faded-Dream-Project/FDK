/*
 * FDK wire probe — development utility, NOT part of the toolkit.
 *
 * Drives the reference implementation (libwayland-client, loaded at runtime
 * via dlopen) against a socket we control, so the exact byte layout of the
 * wire protocol can be captured and compared with FDK's own raw encoder.
 *
 * Requires: libwayland-client.so.0 available at runtime (dev tool only).
 * Builds with: cc -std=c11 -Wall -Wextra -o wire_probe wire_probe.c -ldl
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *sock = (argc > 1) ? argv[1] : "fdk-probe";

	void *lib = dlopen("libwayland-client.so.0", RTLD_NOW);
	if (!lib) {
		fprintf(stderr, "probe: dlopen failed: %s\n", dlerror());
		return 1;
	}

	void *(*connect_fn)(const char *) = dlsym(lib, "wl_display_connect");
	void *(*mcons)(void *, uint32_t, const void *, ...) =
		dlsym(lib, "wl_proxy_marshal_constructor");
	int (*flush_fn)(void *) = dlsym(lib, "wl_display_flush");
	void (*disconnect_fn)(void *) = dlsym(lib, "wl_display_disconnect");
	const void *registry_iface = dlsym(lib, "wl_registry_interface");
	const void *callback_iface = dlsym(lib, "wl_callback_interface");
	const void *compositor_iface = dlsym(lib, "wl_compositor_interface");

	if (!connect_fn || !mcons || !flush_fn || !disconnect_fn ||
	    !registry_iface || !callback_iface || !compositor_iface) {
		fprintf(stderr, "probe: missing libwayland symbol\n");
		return 1;
	}

	void *display = connect_fn(sock);
	if (!display) {
		fprintf(stderr, "probe: wl_display_connect failed\n");
		return 1;
	}

	/* wl_display.get_registry (opcode 1) -> creates the registry proxy */
	void *registry = mcons(display, 1, registry_iface, NULL);
	if (!registry) {
		fprintf(stderr, "probe: get_registry failed\n");
		return 1;
	}

	/* wl_display.sync (opcode 0) -> creates a callback proxy */
	mcons(display, 0, callback_iface, NULL);

	/* wl_registry.bind (opcode 0): name, interface string, version, new_id */
	mcons(registry, 0, compositor_iface,
	      (uint32_t)1, "wl_compositor", (uint32_t)3, NULL);

	flush_fn(display);
	sleep(1); /* give the peer time to drain the socket */
	disconnect_fn(display);
	return 0;
}
