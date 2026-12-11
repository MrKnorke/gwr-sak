#include "CompassDrawings.h"

#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <Windows.h>

#include <mutex>

namespace gwr::core::compass_drawings {

namespace {

std::mutex g_mutex;
compass::Store g_store;
compass::Sender g_sender;
int g_refs = 0;
GW::HookEntry g_hook;
// Set while we hand our own batch to the game's compass, so its echo is not stored twice.
bool g_own_draw = false;

uint64_t Now()
{
    return GetTickCount64();
}

void OnUIMessage(GW::HookStatus*, GW::UI::UIMessage message_id, void* wparam, void*)
{
    if (!wparam) return;
    switch (message_id) {
    case GW::UI::UIMessage::kCompassDraw: {
        if (g_own_draw) return;
        const auto* pak = static_cast<const GW::UI::UIPacket::kCompassDraw*>(wparam);
        if (!pak->points || pak->number_of_points == 0 || pak->number_of_points > 8) return;
        std::vector<compass::IntPoint> pts;
        for (uint32_t i = 0; i < pak->number_of_points; ++i) pts.push_back({pak->points[i].x, pak->points[i].y});
        std::scoped_lock lock(g_mutex);
        g_store.OnDraw(pak->player_number, pak->session_id, pts, Now());
        break;
    }
    case GW::UI::UIMessage::kCompassPing: {
        const auto* pak = static_cast<const GW::UI::UIPacket::kCompassPing*>(wparam);
        std::scoped_lock lock(g_mutex);
        g_store.AddPing(compass::FromCompass({pak->point.x, pak->point.y}), pak->color, Now());
        break;
    }
    default:
        break;
    }
}

// Game thread: sends the batch to the party and shows it on the game's own compass.
void Send(const compass::Batch& batch)
{
    GW::UI::CompassPoint pts[8];
    const size_t n = std::min<size_t>(batch.points.size(), 8);
    if (n == 0) return;
    for (size_t i = 0; i < n; ++i) pts[i] = GW::UI::CompassPoint(batch.points[i].x, batch.points[i].y);
    GW::UI::UIPacket::kCompassDraw packet = {static_cast<uint32_t>(GW::PlayerMgr::GetPlayerNumber()), batch.session, static_cast<uint32_t>(n), pts};
    g_own_draw = true;
    GW::UI::DrawOnCompass(batch.session, static_cast<unsigned>(n), pts);
    GW::UI::SendUIMessage(GW::UI::UIMessage::kCompassDraw, &packet);
    g_own_draw = false;
}

// Caller holds g_mutex.
void SendReady()
{
    compass::Batch batch;
    while (g_sender.TakeBatch(&batch)) {
        GW::GameThread::Enqueue([batch] { Send(batch); });
    }
}

}  // namespace

void Initialize()
{
    if (g_refs++ > 0) return;
    constexpr int kAfterGame = 0x8000;
    GW::UI::RegisterUIMessageCallback(&g_hook, GW::UI::UIMessage::kCompassDraw, OnUIMessage, kAfterGame);
    GW::UI::RegisterUIMessageCallback(&g_hook, GW::UI::UIMessage::kCompassPing, OnUIMessage, kAfterGame);
    GW::StoC::RegisterPacketCallback<GW::Packet::StoC::AgentPinged>(
        &g_hook,
        [](GW::HookStatus*, const GW::Packet::StoC::AgentPinged* pak) {
            std::scoped_lock lock(g_mutex);
            g_store.AddAgentPing(pak->agent_id, Now());
        },
        kAfterGame);
    GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GameSrvTransfer>(
        &g_hook,
        [](GW::HookStatus*, GW::Packet::StoC::GameSrvTransfer*) {
            std::scoped_lock lock(g_mutex);
            g_store.Clear();
        },
        kAfterGame);
}

void Terminate()
{
    if (g_refs == 0 || --g_refs > 0) return;
    GW::UI::RemoveUIMessageCallback(&g_hook);
    GW::StoC::RemoveCallbacks(&g_hook);
    std::scoped_lock lock(g_mutex);
    g_store.Clear();
}

void Get(std::vector<compass::Segment>& segments, std::vector<compass::Ping>& pings)
{
    std::scoped_lock lock(g_mutex);
    g_store.Expire(Now());
    segments = g_store.Segments();
    pings = g_store.Pings();
}

void StrokeDown(float x, float y)
{
    std::scoped_lock lock(g_mutex);
    g_sender.Down({x, y}, Now());
}

void StrokeMove(float x, float y)
{
    std::scoped_lock lock(g_mutex);
    g_sender.Move({x, y}, Now(), g_store);
    SendReady();
}

void StrokeUp()
{
    std::scoped_lock lock(g_mutex);
    g_sender.Up(Now(), g_store);
    SendReady();
}

void StrokeCancel()
{
    std::scoped_lock lock(g_mutex);
    g_sender.Cancel();
}

bool StrokeActive()
{
    std::scoped_lock lock(g_mutex);
    return g_sender.Active();
}

}
