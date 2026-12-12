/* server.c: virtual-time scheduling and checked, room-scoped client sessions. */

#include <math.h>

#include "generation.h"
#include "nn3d/server.h"

/* Invalidates the slot before notifying the game, retaining the old client snapshot. */
static void server_remove(server_t *server, server_slot_t *slot, bool timed_out);
/* Starts one session after the caller has rejected duplicate connections. */
static server_status_t server_join(server_t *server, size_t index, net_t *endpoint,
                                   net_peer_t peer, size_t room, void *data);

server_status_t server_init(server_t *server, server_cfg_t cfg)
{
    timestep_t clock;
    if (server == NULL || cfg.event == NULL || cfg.capacity == 0 ||
        cfg.capacity > NET_MAX_PEERS || cfg.messages_per_client == 0 ||
        cfg.messages_per_tick == 0 || !isfinite(cfg.timestep.step_s) ||
        !isfinite(cfg.timestep.max_frame_s) || timestep_init(&clock, cfg.timestep) != TIMESTEP_OK)
        return SERVER_ERR_ARG;
    *server = (server_t){.cfg = cfg, .clock = clock};
    return SERVER_OK;
}

server_status_t server_advance(server_t *server, float elapsed_s)
{
    if (server == NULL || !isfinite(elapsed_s) || elapsed_s < 0)
        return SERVER_ERR_ARG;
    timestep_cfg_t cfg = server->clock.cfg;
    float due = server->clock.accumulator_s + elapsed_s;
    if (elapsed_s > cfg.max_frame_s || due >= ((float)cfg.max_steps + 1) * cfg.step_s)
        server->overruns++;
    if (elapsed_s > server->worst_frame_s)
        server->worst_frame_s = elapsed_s;
    size_t steps = 0;
    (void)timestep_advance(&server->clock, &steps, elapsed_s);
    for (size_t step = 0; step < steps; step++) {
        server->tick++;
        server->messages = 0;
        for (size_t i = 0; i < server->cfg.capacity; i++)
            server->slots[i].messages = 0;
        if (server->cfg.poll_tick && !server->cfg.poll_tick(server->cfg.context))
            return SERVER_ERR_POLL;
        for (size_t i = 0; i < server->cfg.capacity; i++) {
            server_slot_t *slot = &server->slots[i];
            if (slot->client.ref.generation != 0 && server->cfg.idle_ticks != 0 &&
                server->tick - slot->last_message >= server->cfg.idle_ticks)
                server_remove(server, slot, true);
        }
        server_event_t event = {.kind = SERVER_TICK, .tick = server->tick};
        server->cfg.event(server->cfg.context, &event);
    }
    return SERVER_OK;
}

server_status_t server_receive(server_t *server, net_t *endpoint, const net_event_t *event,
                               size_t room, void *data)
{
    if (server == NULL || endpoint == NULL || event == NULL || event->peer.id == 0 ||
        (event->kind != NET_CONNECTED && event->kind != NET_DISCONNECTED &&
         event->kind != NET_DATAGRAM) ||
        (event->kind == NET_DATAGRAM && event->size > NET_DATAGRAM_BYTES))
        return SERVER_ERR_ARG;
    size_t vacant = server->cfg.capacity;
    for (size_t i = 0; i < server->cfg.capacity; i++) {
        server_slot_t *slot = &server->slots[i];
        if (slot->client.ref.generation == 0) {
            vacant = i;
            continue;
        }
        if (slot->client.endpoint != endpoint || slot->client.peer.id != event->peer.id)
            continue;
        if (event->kind == NET_CONNECTED)
            return SERVER_ERR_PEER;
        if (event->kind == NET_DISCONNECTED) {
            server_remove(server, slot, false);
            return SERVER_OK;
        }
        if (slot->messages >= server->cfg.messages_per_client ||
            server->messages >= server->cfg.messages_per_tick)
            return SERVER_LIMIT;
        slot->messages++;
        server->messages++;
        slot->last_message = server->tick;
        server_event_t message = {.kind = SERVER_MESSAGE,
                                  .tick = server->tick,
                                  .client = slot->client,
                                  .bytes = event->bytes,
                                  .size = event->size};
        server->cfg.event(server->cfg.context, &message);
        return SERVER_OK;
    }
    if (event->kind != NET_CONNECTED)
        return SERVER_ERR_PEER;
    if (vacant == server->cfg.capacity)
        return SERVER_FULL;
    return server_join(server, vacant, endpoint, event->peer, room, data);
}

server_status_t server_resolve(const server_t *server, server_client_t *out, nn_ref_t ref)
{
    if (server == NULL || out == NULL)
        return SERVER_ERR_ARG;
    if (ref.slot >= server->cfg.capacity || ref.generation == 0 ||
        server->slots[ref.slot].client.ref.generation != ref.generation)
        return SERVER_ERR_PEER;
    *out = server->slots[ref.slot].client;
    return SERVER_OK;
}

server_status_t server_leave(server_t *server, nn_ref_t ref)
{
    server_client_t client;
    server_status_t status = server_resolve(server, &client, ref);
    if (status != SERVER_OK)
        return status;
    server_remove(server, &server->slots[ref.slot], false);
    return SERVER_OK;
}

server_status_t server_kick(server_t *server, nn_ref_t ref, const uint8_t *reason, size_t size)
{
    if (!reason || !size || size > NET_DATAGRAM_BYTES)
        return SERVER_ERR_ARG;
    server_client_t client;
    server_status_t status = server_resolve(server, &client, ref);
    if (status != SERVER_OK)
        return status;
    net_status_t sent = net_send(client.endpoint, client.peer, reason, size);
    server_remove(server, &server->slots[ref.slot], false);
    net_status_t closed = net_disconnect(client.endpoint, client.peer);
    return sent == NET_OK && closed == NET_OK ? SERVER_OK : SERVER_ERR_SEND;
}

server_status_t server_broadcast(const server_t *server, size_t *out_sent, size_t room,
                                 const uint8_t *bytes, size_t size)
{
    if (server == NULL || out_sent == NULL || size > NET_DATAGRAM_BYTES ||
        (bytes == NULL && size != 0))
        return SERVER_ERR_ARG;
    *out_sent = 0;
    server_status_t status = SERVER_OK;
    for (size_t i = 0; i < server->cfg.capacity; i++) {
        const server_client_t *client = &server->slots[i].client;
        if (client->ref.generation == 0 || client->room != room)
            continue;
        if (net_send(client->endpoint, client->peer, bytes, size) == NET_OK)
            (*out_sent)++;
        else
            status = SERVER_ERR_SEND;
    }
    return status;
}

static void server_remove(server_t *server, server_slot_t *slot, bool timed_out)
{
    server_event_t event = {.kind = SERVER_LEAVE,
                            .tick = server->tick,
                            .client = slot->client,
                            .timed_out = timed_out};
    *slot = (server_slot_t){0};
    server->cfg.event(server->cfg.context, &event);
}

static server_status_t server_join(server_t *server, size_t index, net_t *endpoint,
                                   net_peer_t peer, size_t room, void *data)
{
    nn_ref_t ref = {.slot = index, .generation = nn_issue_generation()};
    if (ref.generation == 0)
        return SERVER_ERR_GENERATION;
    server_client_t client = {ref, endpoint, peer, room, data};
    server->slots[index] = (server_slot_t){.client = client, .last_message = server->tick};
    server_event_t event = {.kind = SERVER_JOIN, .tick = server->tick, .client = client};
    server->cfg.event(server->cfg.context, &event);
    return SERVER_OK;
}
