/* udp.c: one nonblocking socket carries all peers' datagrams. */

#include <assert.h>
#include <errno.h>
#include <string.h>

#include "native.h"

/* Limit the work one call can take away from the simulation tick. */
enum { UDP_RECEIVE_ATTEMPTS = 16 };

/* Reads one datagram. NET_AGAIN means skip it or retry an interrupted read. */
static net_status_t udp_receive(native_net_t *net, net_event_t *out);
/* Resolves a sender or admits a new UDP peer when the listener has capacity. */
static native_peer_t *udp_sender(native_net_t *net, const struct sockaddr_storage *address,
                                 socklen_t len);

net_status_t native_udp_poll(native_net_t *net, net_event_t *out)
{
    assert(net != NULL && out != NULL);
    for (size_t i = 0; i < UDP_RECEIVE_ATTEMPTS; i++) {
        net_status_t status = udp_receive(net, out);
        if (status != NET_AGAIN)
            return status;
    }
    /* At the budget boundary distinguish an empty socket from one needing another poll. */
    struct pollfd descriptor = {.fd = net->fd, .events = POLLIN};
    int ready = poll(&descriptor, 1, 0);
    if (ready < 0)
        return errno == EINTR ? NET_AGAIN : NET_ERR_IO;
    return ready == 0 ? NET_EMPTY : NET_AGAIN;
}

net_status_t native_udp_send(native_net_t *net, native_peer_t *peer, const uint8_t *bytes,
                             size_t size)
{
    ssize_t sent = net->server ? sendto(net->fd, bytes, size, 0, (struct sockaddr *)&peer->address,
                                        peer->address_size)
                               : send(net->fd, bytes, size, 0);
    if (sent >= 0)
        return (size_t)sent == size ? NET_OK : NET_ERR_IO;
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS ? NET_DROPPED : NET_ERR_IO;
}

static net_status_t udp_receive(native_net_t *net, net_event_t *out)
{
    assert(net != NULL && out != NULL);
    struct sockaddr_storage address = {0};
    socklen_t len = sizeof(address);
    uint8_t bytes[NET_DATAGRAM_BYTES + 1];
    ssize_t received =
        recvfrom(net->fd, bytes, sizeof(bytes), 0, (struct sockaddr *)&address, &len);
    if (received < 0) {
        if (errno == EINTR)
            return NET_AGAIN;
        return errno == EAGAIN || errno == EWOULDBLOCK ? NET_EMPTY : NET_ERR_IO;
    }
    if ((size_t)received > NET_DATAGRAM_BYTES)
        return NET_AGAIN;
    native_peer_t *peer = udp_sender(net, &address, len);
    if (peer == NULL)
        return NET_AGAIN;
    peer->since = native_now();
    peer->phase = SLOT_OPEN;
    *out = (net_event_t){.kind = NET_DATAGRAM, .peer = peer->peer, .size = (size_t)received};
    memcpy(out->bytes, bytes, out->size);
    if (!peer->announced) {
        net->pending = *out;
        net->has_pending = true;
        peer->announced = true;
        *out = (net_event_t){.kind = NET_CONNECTED, .peer = peer->peer};
    }
    return NET_OK;
}

static native_peer_t *udp_sender(native_net_t *net, const struct sockaddr_storage *address,
                                 socklen_t len)
{
    assert(net != NULL && address != NULL);
    for (size_t i = 0; i < NET_MAX_PEERS; i++) {
        native_peer_t *peer = &net->peers[i];
        if (peer->phase == SLOT_OPEN && native_equal(&peer->address, address, true))
            return peer;
    }
    return net->server ? native_claim(net, address, len) : NULL;
}
