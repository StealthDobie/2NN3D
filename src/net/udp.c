/* udp.c: one nonblocking socket carries all peers' datagrams. */

#include <errno.h>
#include <string.h>

#include "native.h"

net_status_t native_udp_poll(native_net_t *net, net_event_t *out)
{
    if (!native_ready(net->fd, POLLIN))
        return NET_EMPTY;
    struct sockaddr_storage address = {0};
    socklen_t len = sizeof(address);
    uint8_t bytes[NET_DATAGRAM_BYTES + 1];
    ssize_t received =
        recvfrom(net->fd, bytes, sizeof(bytes), 0, (struct sockaddr *)&address, &len);
    if (received < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? NET_EMPTY : NET_ERR_IO;
    if ((size_t)received > NET_DATAGRAM_BYTES)
        return NET_EMPTY;
    native_peer_t *peer = NULL;
    for (size_t i = 0; i < NET_MAX_PEERS; i++) {
        native_peer_t *p = &net->peers[i];
        if (p->phase == SLOT_OPEN && native_equal(&p->address, &address, true)) {
            peer = p;
            break;
        }
    }
    if (peer == NULL && net->server)
        peer = native_claim(net, &address, len);
    if (peer == NULL)
        return NET_EMPTY;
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
