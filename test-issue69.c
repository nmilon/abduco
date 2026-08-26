/* Deterministic regression test for abduco #69.
 * #includes abduco.c (main renamed) to reach its static read_all/recv_packet,
 * then feeds recv_packet a fragmented packet on a NON-BLOCKING socket:
 * header + first half of the body now, the remainder after 150ms (the exact
 * "partial read, rest still in flight" condition #69 hits under latency).
 *   OLD read_all returns a short count on EAGAIN -> recv_packet -> false (bug).
 *   NEW read_all poll()-waits -> recv_packet -> true + intact body (fixed).
 */
#define main abduco_real_main
#include "abduco.c"
#undef main
#include <pthread.h>

struct warg { int fd; const char *buf; size_t off, len; int delay_ms; };
static void *delayed_writer(void *p) {
	struct warg *a = p;
	struct timespec ts = { a->delay_ms/1000, (a->delay_ms%1000)*1000000L };
	nanosleep(&ts, NULL);
	if (write(a->fd, a->buf + a->off, a->len - a->off) < 0) perror("late write");
	return NULL;
}

int main(void) {
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) { perror("socketpair"); return 2; }
	fcntl(sv[0], F_SETFL, fcntl(sv[0], F_GETFL) | O_NONBLOCK);   /* reader non-blocking, like abduco */

	Packet pkt; memset(&pkt, 0, sizeof pkt);
	pkt.type = MSG_CONTENT; pkt.len = 200;
	for (uint32_t i = 0; i < pkt.len; i++) pkt.u.msg[i] = (char)('A' + (i % 26));
	const char *raw = (const char *)&pkt;
	size_t total = packet_header_size() + pkt.len;
	size_t first = packet_header_size() + pkt.len/2;   /* header + half the body */

	if (write(sv[1], raw, first) < 0) { perror("write"); return 2; }
	pthread_t th; struct warg wa = { sv[1], raw, first, total, 150 };
	pthread_create(&th, NULL, delayed_writer, &wa);

	Packet got; memset(&got, 0, sizeof got);
	bool ok = recv_packet(sv[0], &got);
	pthread_join(th, NULL);

	int intact = ok && got.type == MSG_CONTENT && got.len == 200 &&
	             memcmp(got.u.msg, pkt.u.msg, 200) == 0;
	printf("recv_packet=%s  body_intact=%s  ", ok?"true":"false", intact?"yes":"no");
	if (intact) { printf("=> PASS (reassembled fragmented packet)\n"); return 0; }
	printf("=> FAIL (dropped fragmented packet — the #69 bug)\n"); return 1;
}
