// Socket includes BEFORE windows.h (which httplib pulls in)
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <algorithm>
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#endif

#include "ui/CharacterPreview.h"
#include "core/EngineAPIServer.h"
#include "core/LoadProgress.h"
#include "core/DiceSystem.h"
#include "core/ItemRegistry.h"
#include "core/WeaponStrike.h"
#include "core/StructureBriefSchema.h"
#include "core/StructureBrief.h"
#include "core/StructureBriefValidator.h"
#include <fstream>
#include <sstream>

// cpp-httplib for the HTTP server
#include <httplib.h>

#include <iostream>
#include <chrono>
#include "utils/Logger.h"

// Socket includes for non-Windows
#ifndef _WIN32
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#endif

namespace Phyxel {
namespace Core {

// ============================================================================
// Implementation detail — holds the httplib::Server
// ============================================================================

struct EngineAPIServer::Impl {
    httplib::Server server;
};

// ============================================================================
// Construction / Destruction
// ============================================================================

EngineAPIServer::EngineAPIServer(APICommandQueue* commandQueue, int port, JobSystem* jobSystem)
    : m_commandQueue(commandQueue)
    , m_jobSystem(jobSystem)
    , m_port(port)
    , m_impl(std::make_unique<Impl>())
{
}

EngineAPIServer::~EngineAPIServer() {
    stop();
}

// ============================================================================
// Port Availability Check
// ============================================================================

bool EngineAPIServer::isPortAvailable(int port) {
#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        return false;
    }
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        WSACleanup();
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<u_short>(port));
    int result = bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    closesocket(sock);
    WSACleanup();
    return result == 0;
#else
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    int result = ::bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    close(sock);
    return result == 0;
#endif
}

// ============================================================================
// Lifecycle
// ============================================================================

bool EngineAPIServer::start() {
    if (m_running.load()) {
        LOG_WARN("EngineAPIServer", "Server already running on port {}", m_port);
        return false;
    }

    // Pre-flight check: is the port already in use?
    if (!isPortAvailable(m_port)) {
        LOG_ERROR("EngineAPIServer", "Port {} is already in use — another engine instance may be running", m_port);
        return false;
    }

    setupRoutes();
    m_shouldStop.store(false);

    m_thread = std::thread([this]() { serverThread(); });

    // Wait briefly for the server to start listening
    for (int i = 0; i < 50; ++i) {
        if (m_running.load()) break;
        if (m_listenFailed.load()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    if (m_running.load()) {
        LOG_INFO("EngineAPIServer", "HTTP API server started on port {}", m_port);
    } else {
        LOG_ERROR("EngineAPIServer", "Failed to start HTTP API server on port {}", m_port);
    }
    return m_running.load();
}

void EngineAPIServer::stop() {
    if (!m_running.load()) return;

    m_shouldStop.store(true);
    m_impl->server.stop();

    if (m_thread.joinable()) {
        m_thread.join();
    }

    m_running.store(false);
    LOG_INFO("EngineAPIServer", "HTTP API server stopped");
}

void EngineAPIServer::serverThread() {
    m_running.store(true);
    // Dual stack: "localhost" resolves to ::1 FIRST on Windows, and an IPv4-only listener made every client that
    // used it (Python urllib/httpx, the MCP server, the sessions' audit scripts) wait ~2 s for the refused IPv6
    // connect before falling back to 127.0.0.1 -- 2.1 s per call vs 15 ms (EndarSpire2 2027-01-02: an audit's
    // "0.1 s" samples were 2 s apart, so a 0.8 s held key had ended by the second sample). Plain IPv4 if the host
    // has no IPv6.
    m_impl->server.set_ipv6_v6only(false);
    bool ok = m_impl->server.listen("::", m_port);
    if (!ok && !m_shouldStop.load()) {
        LOG_WARN("EngineAPIServer", "dual-stack listen on [::]:{} failed; trying IPv4 only", m_port);
        ok = m_impl->server.listen("0.0.0.0", m_port);
    }
    if (!ok && !m_shouldStop.load()) {
        LOG_ERROR("EngineAPIServer", "listen() failed on port {} — port may be in use", m_port);
        m_listenFailed.store(true);
    }
    m_running.store(false);
}

// ============================================================================
// Route Setup
// ============================================================================

void EngineAPIServer::setupRoutes() {
    auto& srv = m_impl->server;

    // CORS headers for browser-based tools
    srv.set_default_headers({
        {"Access-Control-Allow-Origin", "*"},
        {"Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS"},
        {"Access-Control-Allow-Headers", "Content-Type, Authorization"}
    });

    // OPTIONS preflight handler
    srv.Options(".*", [](const httplib::Request&, httplib::Response& res) {
        res.status = 204;
    });

    // ====================================================================
    // GET /api/status — Health check
    // ====================================================================
    srv.Get("/api/status", [this](const httplib::Request&, httplib::Response& res) {
        json response = {
            {"status", "ok"},
            {"engine", "phyxel"},
            {"api_version", "1.0"},
            {"port", m_port},
            // Which configuration this process was compiled as. Perf tooling refuses Debug
            // (tools/perf_harness.py): Debug numbers are not representative of shipped perf.
#ifdef NDEBUG
            {"build_config", "Release"}
#else
            {"build_config", "Debug"}
#endif
        };
        // A game-definition load in progress (LoadProgress.h): answered here because the game loop is busy with it.
        response["load"] = LoadProgress::instance().json();
        // Game-loop heartbeat (answered off the loop): whether calls that go through the loop will be serviced now.
        if (m_commandQueue) {
            const int64_t since = m_commandQueue->msSinceLastDrain(), gap = m_commandQueue->lastDrainGapMs();
            response["game_loop"] = {{"ms_since_last_tick", since}, {"last_tick_gap_ms", gap},
                                     {"ms_since_last_stall", m_commandQueue->msSinceLastStall()},
                                     {"queued", m_commandQueue->approximateSize()},
                                     {"responsive", m_commandQueue->responsive()}};
        }
        res.set_content(response.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/engine/status — Rich engine state for lifecycle controllers
    //
    // Returns mode + loaded asset/project so external pipelines (Python
    // interaction_pipeline, CI, /interaction-pipeline skill) can detect
    // "engine is already running in the correct mode" and skip a relaunch.
    // Falls back to a minimal payload if no handler is registered.
    // ====================================================================
    srv.Get("/api/engine/status", [this](const httplib::Request&, httplib::Response& res) {
        json response;
        if (m_engineStatusHandler) {
            response = m_engineStatusHandler();
        } else {
            response = {
                {"running", true},
                {"mode", "unknown"},
                {"loaded_asset", nullptr},
                {"loaded_project", nullptr},
                {"port", m_port}
            };
        }
        // Ensure required fields are always present
        if (!response.contains("running"))        response["running"]        = true;
        if (!response.contains("mode"))           response["mode"]           = "unknown";
        if (!response.contains("loaded_asset"))   response["loaded_asset"]   = nullptr;
        if (!response.contains("loaded_project")) response["loaded_project"] = nullptr;
        response["port"] = m_port;
        res.set_content(response.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/engine/shutdown — Request orderly shutdown
    //
    // Queues a "engine_shutdown" action. The main loop is expected to
    // honor it on the next frame. Returns immediately; the lifecycle
    // controller then verifies via process death.
    // ====================================================================
    srv.Post("/api/engine/shutdown", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("engine_shutdown", {}, 2000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/entities — List all entities
    // ====================================================================
    srv.Get("/api/entities", [this](const httplib::Request&, httplib::Response& res) {
        if (m_entityListHandler) {
            json result = m_entityListHandler();
            json response = {{"entities", result}};
            res.set_content(response.dump(), "application/json");
        } else {
            json err = {{"error", "Entity list handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // Animation Control Endpoints
    // ====================================================================

    // GET /api/segment_debug — Segment collision box debug info
    // Query: ?id=player  (optional, defaults to player character)
    srv.Get("/api/segment_debug", [this](const httplib::Request& req, httplib::Response& res) {
        std::string id = req.get_param_value("id");
        if (m_segmentDebugHandler) {
            res.set_content(m_segmentDebugHandler(id).dump(), "application/json");
        } else {
            res.set_content("{\"error\":\"handler not set\"}", "application/json");
        }
    });

    // GET /api/animation/list — List animation clips for an entity
    // Query: ?id=npc_Alpha_Wolf
    srv.Get("/api/animation/list", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["id"] = req.get_param_value("id");
        json result = queueAndWait("list_animations", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/animation/state — Get current animation state for an entity
    // Query: ?id=npc_Alpha_Wolf
    srv.Get("/api/animation/state", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["id"] = req.get_param_value("id");
        json result = queueAndWait("get_animation_state", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/animation/grounding?id=... — A5 terrain foot-solve readback (corrections and pelvis
    // shift in world units, ankle pitch in degrees, per-foot probe_ok, the knobs in force).
    srv.Get("/api/animation/grounding", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["id"] = req.get_param_value("id");
        json result = queueAndWait("get_animation_grounding", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/debug/foot_ik — A5 grounding knobs for one character.
    // Body: { "id": "npc_x", "enabled": true, "max_corr_u": 0.49, "probe_half_width_u": 0.05, "body_range_u": 0.27 }
    // Omitted = unchanged; every field echoed back with the clamps applied.
    srv.Post("/api/debug/foot_ik", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("set_foot_ik", params, 5000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/animation/seat?id=... — A4 seated-solve readback (pelvis/feet errors in world
    // units, thigh angle and lean in degrees, armrest contacts 0-2, weight 0..1).
    srv.Get("/api/animation/seat", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["id"] = req.get_param_value("id");
        json result = queueAndWait("get_animation_seat", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/animation/transitions?id=... — A3 transition graph readback: the plan's edges
    // (from, to, blend seconds, phaseSync), the default blend, and the crossfade in flight.
    srv.Get("/api/animation/transitions", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["id"] = req.get_param_value("id");
        json result = queueAndWait("get_animation_transitions", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/animation/factors — A3 composition factors for a character.
    // Body: { "id": "npc_x", "grip": "2h_heavy", "load": "none", "condition": "fresh", "mood": "neutral" }
    // Omitted fields are unchanged; the response echoes the resulting factors and active layers.
    srv.Post("/api/animation/factors", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_animation_factors", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/animation/play — Play a named animation clip
    // Body: { "id": "npc_01", "animation": "walk", "loop": true }
    srv.Post("/api/animation/play", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("play_animation", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/animation/state — Force a state machine state
    // Body: { "id": "npc_01", "state": "Walk" }
    srv.Post("/api/animation/state", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_animation_state", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/animation/blend — Set blend duration
    // Body: { "id": "npc_01", "duration": 0.3 }
    srv.Post("/api/animation/blend", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_blend_duration", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/animation/reload — Hot-reload animation clips from file
    // Body: { "id": "npc_01", "animFile": "path/to/file.anim" }
    srv.Post("/api/animation/reload", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("reload_animation", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/animation/seek — Pause + scrub to normalised time [0, 1]
    // Body: { "id": "player", "time": 0.5 }
    srv.Post("/api/animation/seek", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("seek_animation", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/animation/resume — Unpause a paused animation
    // Body: { "id": "player" }
    srv.Post("/api/animation/resume", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("resume_animation", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/entity/:id/bones — World-space bone AABBs for an animated entity
    // Must be registered BEFORE /api/entity/(.*) to avoid greedy matching
    // ====================================================================
    srv.Get(R"(/api/entity/([^/]+)/bones)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string entityId = req.matches[1].str();
        json params = {{"id", entityId}};
        json result = queueAndWait("get_bone_positions", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/entity/:id/movement — Entity movement state
    // Must be registered BEFORE /api/entity/(.*) to avoid greedy matching
    // ====================================================================
    srv.Get(R"(/api/entity/([^/]+)/movement)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string entityId = req.matches[1].str();
        json params = {{"id", entityId}};
        json result = queueAndWait("entity_movement_state", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/entity/:id — Get entity details
    // ====================================================================
    // Not "/<id>/equipment": that route is registered later and the greedy (.*) swallowed it, so
    // get_equipment always answered "Entity not found: <id>/equipment" (found 2026-12-24, H2).
    srv.Get(R"(/api/entity/((?!.*/equipment$).*))", [this](const httplib::Request& req, httplib::Response& res) {
        std::string id = req.matches[1];
        if (id.empty()) {
            json err = {{"error", "Entity ID required"}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
            return;
        }

        if (m_entityDetailHandler) {
            json result = m_entityDetailHandler(id);
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Entity detail handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/spawn — Spawn a new entity
    // Body: { "type": "physics"|"spider"|"animated", "position": {"x":0,"y":20,"z":0},
    //         "id": "npc_01" (optional), "animFile": "..." (for animated) }
    // ====================================================================
    srv.Post("/api/entity/spawn", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/move — Move an entity
    // Body: { "id": "npc_01", "position": {"x":10,"y":20,"z":30} }
    // ====================================================================
    srv.Post("/api/entity/move", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("move_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/remove — Remove an entity
    // Body: { "id": "npc_01" }
    // ====================================================================
    srv.Post("/api/entity/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/damage — Deal damage to an entity
    // Body: { "id": "npc_01", "amount": 25.0, "source": "player" }
    // ====================================================================
    srv.Post("/api/entity/damage", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("damage_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/heal — Heal an entity
    // Body: { "id": "npc_01", "amount": 30.0 }
    // ====================================================================
    srv.Post("/api/entity/heal", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("heal_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/set_health — Set entity health directly
    // Body: { "id": "npc_01", "health": 50.0 } or { "id": "npc_01", "maxHealth": 200.0 }
    // ====================================================================
    srv.Post("/api/entity/set_health", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_entity_health", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/kill — Kill an entity
    // Body: { "id": "npc_01" }
    // ====================================================================
    srv.Post("/api/entity/kill", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("kill_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entity/revive — Revive a dead entity
    // Body: { "id": "npc_01", "healthPercent": 0.5 }
    // ====================================================================
    srv.Post("/api/entity/revive", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("revive_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/world/voxel?x=0&y=0&z=0 — Query voxel at position
    // ====================================================================
    srv.Get("/api/world/voxel", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_voxelQueryHandler) {
            json err = {{"error", "Voxel query handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }

        int x = 0, y = 0, z = 0;
        if (req.has_param("x")) x = std::stoi(req.get_param_value("x"));
        if (req.has_param("y")) y = std::stoi(req.get_param_value("y"));
        if (req.has_param("z")) z = std::stoi(req.get_param_value("z"));

        json result = m_voxelQueryHandler(x, y, z);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/world/baked_light?x=0&y=0&z=0 — the BAKED per-cell light at a world cell.
    // Returns skylight and coloured block light, each 0-15, straight from the chunk that owns
    // the cell. This is the only way to read the stored light field as NUMBERS; before it, its
    // behaviour could only be guessed at from screenshots.
    // ====================================================================
    srv.Get("/api/world/baked_light", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_bakedLightQueryHandler) {
            json err = {{"error", "Baked light query handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        int x = 0, y = 0, z = 0;
        if (req.has_param("x")) x = std::stoi(req.get_param_value("x"));
        if (req.has_param("y")) y = std::stoi(req.get_param_value("y"));
        if (req.has_param("z")) z = std::stoi(req.get_param_value("z"));
        json result = m_bakedLightQueryHandler(x, y, z);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/world/voxel — Place a voxel
    // Body: { "x": 0, "y": 0, "z": 0, "material": "stone" (optional) }
    // ====================================================================
    srv.Post("/api/world/voxel", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("place_voxel", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/subcube — Place a subcube
    // Body: { "x": 0, "y": 0, "z": 0, "sx": 0, "sy": 0, "sz": 0, "material": "Stone" (optional) }
    // (x,y,z) = parent cube world position, (sx,sy,sz) = subcube position within cube (0-2 each)
    // ====================================================================
    srv.Post("/api/world/subcube", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("place_subcube", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/subcube/remove — Remove a subcube
    // Body: { "x": 0, "y": 0, "z": 0, "sx": 0, "sy": 0, "sz": 0 }
    // ====================================================================
    srv.Post("/api/world/subcube/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_subcube", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/microcube — Place a microcube
    // Body: { "x":0,"y":0,"z":0, "sx":0,"sy":0,"sz":0, "mx":0,"my":0,"mz":0, "material":"Stone" }
    // (x,y,z) = parent cube, (sx,sy,sz) = subcube pos, (mx,my,mz) = microcube pos (each 0-2)
    // ====================================================================
    srv.Post("/api/world/microcube", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("place_microcube", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/microcube/remove — Remove a microcube
    // Body: { "x":0,"y":0,"z":0, "sx":0,"sy":0,"sz":0, "mx":0,"my":0,"mz":0 }
    // ====================================================================
    srv.Post("/api/world/microcube/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_microcube", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/subcubes/batch — Place multiple subcubes
    // Body: { "subcubes": [{"x":0,"y":0,"z":0,"sx":0,"sy":0,"sz":0,"material":"Stone"}, ...] }
    // ====================================================================
    srv.Post("/api/world/subcubes/batch", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("place_subcubes_batch", params, 15000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/microcubes/batch — Place multiple microcubes
    // Body: { "microcubes": [{"x":0,"y":0,"z":0,"sx":0,"sy":0,"sz":0,"mx":0,"my":0,"mz":0,"material":"Stone"}, ...] }
    // ====================================================================
    srv.Post("/api/world/microcubes/batch", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("place_microcubes_batch", params, 15000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/voxel/remove — Remove a voxel
    // Body: { "x": 0, "y": 0, "z": 0 }
    // ====================================================================
    srv.Post("/api/world/voxel/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_voxel", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/template — Spawn an object template
    // Body: { "name": "castle", "position": {"x":0,"y":0,"z":0}, "static": true }
    // ====================================================================
    srv.Post("/api/world/template", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_template", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/camera — Get camera state
    // ====================================================================
    srv.Get("/api/camera", [this](const httplib::Request&, httplib::Response& res) {
        if (m_cameraHandler) {
            json result = m_cameraHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Camera handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/camera — Set camera position/orientation
    // Body: { "position": {"x":0,"y":20,"z":0}, "yaw": -90.0, "pitch": -20.0 }
    // ====================================================================
    srv.Post("/api/camera", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_camera", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/input/inject — Inject synthetic keyboard/mouse input
    // Body: { "keys": ["W","Space"], "mouse": ["LEFT"], "hold": 0.5 }
    //   or: { "release_all": true }
    // Drives WASD/jump/attack into the running game so an agent can verify
    // player controllability without a physical keyboard (game-production L4).
    // ====================================================================
    srv.Post("/api/input/inject", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("inject_input", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/script — Execute a Python script snippet
    // Body: { "code": "phyxel.get_app().create_physics_character(0, 20, 0)" }
    // ====================================================================
    srv.Post("/api/script", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("run_script", params, 10000); // longer timeout for scripts
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/state — Full world state snapshot
    // ====================================================================
    srv.Get("/api/state", [this](const httplib::Request&, httplib::Response& res) {
        if (m_worldStateHandler) {
            json result = m_worldStateHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "World state handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/screenshot — Capture current frame as PNG file
    // Returns: { "path": "screenshots/screenshot_XXX.png", "width": N, "height": N }
    // ====================================================================
    srv.Get("/api/screenshot", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("format")) params["format"] = req.get_param_value("format");
        json result = queueAndWait("capture_screenshot", params, 10000);
        if (result.contains("error")) {
            res.status = 500;
        }
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/orbit-screenshots — Capture 6-angle orbit around a world position
    // Body: { "x": float, "y": float, "z": float, "radius": float }
    // Optional: "views": ["north","south","east","west","top","iso"] to subset
    // Returns: { "success": true, "screenshots": [{"view","path","width","height"}] }
    // ====================================================================
    srv.Post("/api/orbit-screenshots", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            float ax = params.value("x", 0.0f);
            float ay = params.value("y", 16.0f);
            float az = params.value("z", 0.0f);
            float r  = params.value("radius", 4.0f);
            float d  = r * 2.5f;
            float h  = r * 0.5f;

            // front = (cos(yaw°), sin(yaw°)) — confirmed from camera.cpp
            struct View { std::string name; float cx, cy, cz, yaw, pitch; };
            std::vector<View> allViews = {
                {"north", ax,     ay+h,   az-d,    90.0f, -15.0f},  // camera S of asset, faces +Z
                {"south", ax,     ay+h,   az+d,   -90.0f, -15.0f},  // camera N of asset, faces -Z
                {"east",  ax-d,   ay+h,   az,       0.0f, -15.0f},  // camera W of asset, faces +X
                {"west",  ax+d,   ay+h,   az,     180.0f, -15.0f},  // camera E of asset, faces -X
                {"top",   ax,     ay+d,   az,      -90.0f, -88.0f}, // above, looking down
                {"iso",   ax+d,   ay+d*0.6f, az+d, 225.0f, -25.0f}, // NE corner, faces SW
            };

            // Filter to requested views if provided
            std::set<std::string> requested;
            if (params.contains("views") && params["views"].is_array()) {
                for (auto& v : params["views"]) requested.insert(v.get<std::string>());
            }

            // Bounded (feedback 2026-12-18: four views on a stalled frame loop ran ~70 s with no overall limit -
            // two 5 s warm-ups + 4 x (5 s move + 10 s capture) - and left the camera wherever it stopped).
            // One deadline covers the whole call ("timeout_ms", default 20 s, max 60 s); the first step that
            // misses it stops the orbit with the step named, and the camera always goes back to where it was.
            const int budgetMs = std::clamp(params.value("timeout_ms", 20000), 1000, 60000);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(budgetMs);
            auto msLeft = [&]() {
                return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()).count());
            };
            json original = m_cameraHandler ? m_cameraHandler() : json();
            // A game camera (third/first person, a rig) re-places itself on the player every frame, so a pose set
            // on it never shows: the orbit used to capture the player-follow view (feedback 2026-12-19: close-ups
            // and an empty frame while the player fell). Orbit in FREE mode; the original mode comes back below.
            const std::string originalMode = original.is_object() ? original.value("mode", std::string()) : "";
            const std::string originalRig = original.is_object() ? original.value("rig", std::string()) : "";
            const bool freeForOrbit = !originalMode.empty() && originalMode != "free";
            std::string failedStep, failedDetail;
            auto step = [&](const std::string& what, const std::string& action, const json& p, int capMs) -> json {
                const int left = msLeft();
                if (left < 200) { failedStep = what; failedDetail = "orbit deadline reached"; return json(); }
                json r = queueAndWait(action, p, std::min(capMs, left));
                if (r.contains("error")) { failedStep = what; failedDetail = r.value("error", std::string("error")); }
                return r;
            };
            auto camFor = [freeForOrbit](const View& v) {
                json c = {{"position", {{"x", v.cx}, {"y", v.cy}, {"z", v.cz}}}, {"yaw", v.yaw}, {"pitch", v.pitch}};
                if (freeForOrbit) c["mode"] = "free";
                return c;
            };

            std::vector<View> views;
            std::vector<std::string> unknown;
            for (const auto& v : allViews)
                if (requested.empty() || requested.count(v.name)) views.push_back(v);
            for (const auto& n : requested) {
                bool known = false;
                for (const auto& v : allViews) known = known || v.name == n;
                if (!known) unknown.push_back(n);
            }
            if (!unknown.empty()) {
                res.status = 400;
                res.set_content(json{{"error", "unknown view(s)"}, {"unknown", unknown},
                                     {"valid", {"north", "south", "east", "west", "top", "iso"}}}.dump(),
                                "application/json");
                return;
            }

            // A running path that carries the camera (a cutscene, a cart ride) re-places it every frame and every
            // view showed the ride (feedback 2026-12-29 skytest). Pause running paths for the orbit, resume after.
            json pausedPaths = json::array();
            if (!views.empty()) {
                const json pc = queueAndWait("path_control", json{{"op", "pause"}, {"id", "*"}}, 3000);
                if (pc.contains("changed")) pausedPaths = pc["changed"];
            }
            // Warm-up: two ticks at the first view so chunk buffers are uploaded before capture.
            if (!views.empty()) {
                step("warm-up 1", "set_camera", camFor(views[0]), 5000);
                if (failedStep.empty()) step("warm-up 2", "set_camera", camFor(views[0]), 5000);
            }
            json screenshots = json::array();
            for (const auto& v : views) {
                if (!failedStep.empty()) break;
                step("move to " + v.name, "set_camera", camFor(v), 5000);
                if (!failedStep.empty()) break;
                // One more frame at the pose: the capture reads the last PRESENTED frame, so capturing straight
                // after the move showed the previous view (2026-12-19: every shot was one view behind).
                step("settle " + v.name, "set_camera", camFor(v), 5000);
                if (!failedStep.empty()) break;
                json cap = step("capture " + v.name, "capture_screenshot", json::object(), 10000);
                if (!failedStep.empty()) break;
                screenshots.push_back({
                    {"view",   v.name},
                    {"path",   cap.value("path", "")},
                    {"width",  cap.value("width", 0)},
                    {"height", cap.value("height", 0)}
                });
            }

            // Put the camera back (its own short wait, outside the orbit budget).
            bool restored = false;
            for (const auto& pid : pausedPaths)
                queueAndWait("path_control", json{{"op", "resume"}, {"id", pid}}, 3000);
            if (original.is_object() && original.contains("position")) {
                json back = {{"position", original["position"]}};
                if (original.contains("yaw")) back["yaw"] = original["yaw"];
                if (original.contains("pitch")) back["pitch"] = original["pitch"];
                if (freeForOrbit) back["mode"] = originalRig.empty() ? originalMode : originalRig;
                restored = !queueAndWait("set_camera", back, 3000).contains("error");
            } else if (!views.empty()) {
                // A host with no camera getter (the standalone --test API): its set_camera parked the camera on
                // each view; hand it back to the game (set_camera {mode} != "free" re-attaches it).
                restored = !queueAndWait("set_camera", json{{"mode", "third_person"}}, 3000).contains("error");
            }

            if (!failedStep.empty()) {
                // 200 with success:false so clients that raise on 5xx still get the partial result + reason.
                res.set_content(json{{"success", false},
                                     {"error", "orbit stopped at '" + failedStep + "': " + failedDetail},
                                     {"screenshots", screenshots},
                                     {"captured", screenshots.size()}, {"requested", views.size()},
                                     {"timeout_ms", budgetMs}, {"camera_restored", restored}, {"paths_paused", pausedPaths}}.dump(),
                                "application/json");
                return;
            }
            json result = {
                {"success",     true},
                {"screenshots", screenshots},
                {"target",      {{"x", ax}, {"y", ay}, {"z", az}}},
                {"radius",      r},
                {"camera_restored", restored}, {"paths_paused", pausedPaths}
            };
            res.set_content(result.dump(), "application/json");

        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET  /api/debug/overlay — Get current debug visualization state
    // POST /api/debug/overlay — Set debug visualization overlay
    // Body: { "enabled": bool, "mode": int }
    // Modes: 0=wireframe, 1=normals, 2=hierarchy, 3=uv, 4=emissive
    // Returns: { "enabled": bool, "mode": int, "mode_name": str }
    // ====================================================================
    srv.Get("/api/debug/overlay", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_debug_overlay", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/debug/editor_panels {"item_equipper": bool} — hide/show editor ImGui panels that
    // overlay the viewport (reference captures must be taken with them hidden). Omitted = unchanged.
    srv.Post("/api/debug/editor_panels", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("editor_panels", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    srv.Post("/api/debug/overlay", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_debug_overlay", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/occlusion — Toggle chunk occlusion culling at runtime
    // Body: { "enabled": bool }
    // Returns: { "success": true, "occlusion_culling": bool, "last_culled_chunks": int }
    // ====================================================================
    srv.Post("/api/debug/occlusion", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_occlusion_culling", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/grass — toggle / tune the grass blade layer at runtime (for FPS A/B + tuning)
    // Body: { "enabled": bool (opt), "radius": float, "bladeHeight": float,
    //         "windStrength": float, "bladesPerVoxel": int,
    //         "bladeStyle": "boxy"|"smooth" (or 1|0) } — omitted/negative fields unchanged.
    // ====================================================================
    srv.Post("/api/debug/grass", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_grass", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/characters — tune the character render budget at runtime.
    // Body: { "capacity": int (parts, soft cap <= physical buffer),
    //         "cullDistance": float } — omitted fields unchanged.
    // Lowering capacity reproduces the pre-fix silent-drop behaviour on demand
    // (docs/CharacterPipelineScaling.md P0.2).
    // ====================================================================
    srv.Post("/api/debug/characters", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_character_budget", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/foliage — toggle / tune the leaf-card foliage layer (FPS A/B + tuning)
    // Body: { "enabled": bool (opt), "cardSize": float, "windStrength": float,
    //         "cardsPerVoxel": int, "radius": float } — omitted/negative fields unchanged.
    // ====================================================================
    srv.Post("/api/debug/foliage", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_foliage", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/wind — tune the shared wind field driving grass + foliage
    // Body: { "dirDegrees": float, "speed": float (0=calm..1=storm), "gustiness": float (0..1) }
    // — omitted fields unchanged. Echoes settings + the derived per-frame state.
    // ====================================================================
    srv.Post("/api/debug/wind", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_wind", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/render_distance — set the camera far plane / chunk render distance
    // Body: { "distance": float }.  NOTE: the runtime default is small (~96).
    // ====================================================================
    srv.Post("/api/debug/render_distance", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_render_distance", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/face_dir_cull — face-direction bucketing A/B (default ON)
    // Body: { "enabled": bool }
    // ====================================================================
    srv.Post("/api/debug/face_dir_cull", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_face_dir_cull", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/far_terrain — far-terrain LOD control/debug
    // Body: { "enabled": bool?, "maxDistance": float?, "debug_tile": bool?, "step": int? }
    // debug_tile builds+uploads the tile containing the camera (synchronous; test rig).
    // ====================================================================
    srv.Post("/api/debug/far_terrain", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_far_terrain", params, 30000);  // sync tile build
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/debug/sky -- celestial bodies, live.
    // Body: { "reset": bool } | { "sizeScale": float } | { "bodies": [...] }; responds with the
    // resulting list, so it also serves as a query. See graphics/CelestialBody.h for the schema.
    srv.Post("/api/debug/sky", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("set_sky", params, 5000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/debug/gi -- M5.1 indirect-light probe field. Body: { "enabled": bool }
    // Default OFF; this increment ships behind a toggle so its cost can be A/B tested live.
    srv.Post("/api/debug/gi", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("set_gi", params, 5000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/debug/tonemap — exposure + tone curve, live.
    // Body: { "exposure": float (opt), "curve": int (opt; 0 = none/raw linear, 1 = AgX) }
    // Exists because the atmosphere model emits physical radiance, so exposure must be calibrated
    // against measured frames rather than guessed, and a rebuild per trial is not workable.
    srv.Post("/api/debug/tonemap", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("set_tonemap", params, 5000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/debug/flood_bypass — switch the per-cell light flood OFF and re-bake, to test by
    // EXPERIMENT which lighting system owns an artifact. Body: { "mask": 0..3 }
    //   bit1 = skylight forced uniform 15   bit2 = block light forced 0
    srv.Post("/api/debug/flood_bypass", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_flood_bypass", params, 60000);   // re-bakes all chunks
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/debug/smooth_lighting — toggle smooth per-corner lighting + set merge tolerance,
    // then re-bake all chunks. Body: { "enabled": bool (opt), "tolerance": int (opt) }
    srv.Post("/api/debug/smooth_lighting", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_smooth_lighting", params, 30000); // re-bakes all chunks
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/debug/depth_prepass {enabled: bool} — P-DP static depth prepass A/B
    // (docs/PerfProgram2026-09.md). Omitted = unchanged; non-boolean refused. Default ON (2026-09-27). Refused
    // (not silently accepted) when the prepass pipelines are unavailable. Echoes enabled, available,
    // ran_last_frame.
    srv.Post("/api/debug/depth_prepass", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_depth_prepass", params).dump(), "application/json");
    });

    // GET / POST /api/quality - the engine-wide quality tier and the knobs every effect reads
    // (core/QualitySettings.h, docs/PerformanceTiers.md section 5 item 1). GET echoes the tier and
    // every knob's resolved value and source. POST {tier, overrides{name: value|null},
    // clear_overrides}: each optional, all-or-nothing, echoes the same state plus applied / clamped.
    srv.Get("/api/quality", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("get_quality", json::object()).dump(), "application/json");
    });
    srv.Post("/api/quality", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"applied", false}}.dump(), "application/json");
            return;
        }
        res.set_content(queueAndWait("set_quality", params).dump(), "application/json");
    });

    // POST /api/debug/effect_time {frozen: bool} - hold the effect clocks for frozen pixel gates
    // that must NOT pause the game (PerfProgram 17.2 step 2). Omitted = unchanged. Echoes state.
    srv.Post("/api/debug/effect_time", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_effect_time", params).dump(), "application/json");
    });

    // POST /api/debug/residents {enabled: bool} - suspend the settlement ResidentSpawner and
    // despawn every resident it owns (false), or resume it (true; it re-derives residents from the
    // persisted locations). A per-NPC remove does not stick: the spawner's rescan re-spawns them.
    // Optional {fauna: bool} does the same for the biome wildlife spawner (a separate population).
    // Echoes enabled, despawned, active, fauna, fauna_despawned, fauna_active.
    // PerfProgram 17.2 step 7 (and step 2's night freeze).
    srv.Post("/api/debug/residents", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_residents", params).dump(), "application/json");
    });

    // POST /api/debug/gi_probe {skip_buried: bool, two_level_trace: bool, phases: 1..32,
    //                           batch_groups: 0..256} - probe-pass options/scheduling A/B
    // (GI-1, GI-2; docs/PerfProgram2026-09.md section 15). Each optional (omitted = unchanged); a
    // non-boolean refuses the request. Both default ON. Echoes both and gi_enabled.
    srv.Post("/api/debug/gi_probe", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_gi_probe_options", params).dump(), "application/json");
    });

    // POST /api/debug/emitter_merge {enabled: bool} — L1 duplicate-emitter merge A/B
    // (docs/PerfProgram2026-09.md). Omitted = unchanged. Re-meshes every chunk so the emissive light
    // list is rebuilt under the new setting; echoes the state and the resulting light count.
    srv.Post("/api/debug/emitter_merge", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_emitter_merge", params, 30000).dump(), "application/json");
    });

    // POST /api/debug/fine_merge — toggle sub/microcube greedy-merge (docs/archive/BinaryGreedyMeshingPlan.md),
    // then re-mesh all chunks for a live A/B. Body: { "enabled": bool }
    srv.Post("/api/debug/fine_merge", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_fine_merge", params, 30000); // re-meshes all chunks
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/animation/record — arm the per-character oracle ring buffer
    // Body: { "id": "npc_x", "frames": 120 }   (A1, docs/AnimationSystemV3Plan.md)
    // Frames are captured on the main thread inside the character's update();
    // this call only ARMS (never waits across frames — queued commands run on
    // the game loop). Returns { armed, frames, cap }.
    // ====================================================================
    srv.Post("/api/animation/record", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("animation_record", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/animation/validate — evaluate the recorded frames with the
    // MotionOracle. Body: { "id": "npc_x", "authored_speed": 1.68 (optional) }
    // Returns the metric struct, the thresholds each value was judged against,
    // per-metric verdicts, frames sampled vs requested.
    // ====================================================================
    srv.Post("/api/animation/validate", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("animation_validate", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/ui/click — inject a synthetic UI click at a screen coordinate
    // Body: { "x": float, "y": float }  (UI/offscreen space = window resolution)
    // Returns: { "success": true, "consumed": bool }. Test hook for HUD/menu buttons.
    // ====================================================================
    // GET /api/localization -- locale, catalogs, missing keys/glyphs; POST {"locale": id} switches (docs/Localization.md).
    srv.Get("/api/localization", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("localization", json::object()).dump(), "application/json");
    });
    srv.Post("/api/localization", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            res.set_content(queueAndWait("localization", json::parse(req.body)).dump(), "application/json");
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("invalid JSON: ") + e.what()}}.dump(), "application/json");
        }
    });

    // GET /api/ui/widgets[?interactive_only=1] -- every widget drawn last UI frame on a visible screen, with its rect.
    srv.Get("/api/ui/widgets", [this](const httplib::Request& req, httplib::Response& res) {
        json params = {{"interactive_only", req.has_param("interactive_only") &&
                                            req.get_param_value("interactive_only") != "0"}};
        res.set_content(queueAndWait("ui_widgets", params).dump(), "application/json");
    });

    // GET /api/ui/previews -- every live 3D character preview (ui/CharacterPreview.h): rig, clip, clips, yaw, draws.
    srv.Get("/api/ui/previews", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(json{{"previews", UI::characterPreviewState()}}.dump(), "application/json");
    });

    srv.Post("/api/ui/click", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("ui_click", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/ui/load_menu — load a menu layout (GameMenuRenderer schema) into the
    // UISystem directly (test hook, bypasses scene transitions). Body: { "layout": {...} }
    // POST /api/ui/unload_menu — remove menu screens.
    // ====================================================================
    // POST /api/ui/drag {from_x,from_y,to_x,to_y} -> {picked, dropped, payload} (G-150).
    srv.Post("/api/ui/drag", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("ui_drag", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    srv.Post("/api/ui/hover", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("ui_hover", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/ui/hover moves the pointer WITHOUT clicking and returns the tooltip shown
    // there (G-148) - an automated run has no mouse, so hover text is otherwise
    // unverifiable except by a human reading a screenshot.
    srv.Post("/api/ui/load_menu", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("ui_load_menu", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });
    srv.Post("/api/ui/unload_menu", [this](const httplib::Request& req, httplib::Response& res) {
        json result = queueAndWait("ui_unload_menu", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/asset-editor/ref-character — Show/hide humanoid reference character
    // Body: { "visible": bool }  — omit to toggle current state
    // Returns: { "success": true, "visible": bool }
    // ====================================================================
    srv.Post("/api/asset-editor/ref-character", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("toggle_ref_character", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/asset-editor/reload — Hot-reload the current template from disk
    // Body: { "path": "<optional new .voxel path>" }
    // Returns: { "success": true, "file": "<path>" }
    // ====================================================================
    // POST /api/asset-editor/save -- docs/VoxelFoundationPlan.md D3-core part 3: Ctrl+S (the switched world's cells as a
    // `# grid: 8` template). Returns {success, path, cells, per_material, from, legacy_source, spawn}.
    // GET /api/asset-editor/info -- what the asset editor painted: {spawn {bounds {min,max} metres, template_cells, ...},
    // origin, ref_character_position}. inspect_template frames its views from the bounds (feedback 2026-12-18).
    srv.Get("/api/asset-editor/info", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("asset_info", json::object());
        res.set_content(result.dump(), "application/json");
    });
    srv.Post("/api/asset-editor/save", [this](const httplib::Request& req, httplib::Response& res) {
        json result = queueAndWait("asset_save", json::object());
        res.set_content(result.dump(), "application/json");
    });

    srv.Post("/api/asset-editor/reload", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("reload_asset", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/render/stats — Last-frame render pass statistics
    // Returns mirror pass state, draw call counts, reflected camera position
    // ====================================================================
    srv.Get("/api/render/stats", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_render_stats", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/logs/level — Set runtime log level for a module or globally
    // Body: { "module": "RenderCoordinator", "level": "debug" }
    //       { "module": "global", "level": "info" }
    // Levels: trace, debug, info, warn, error, off
    // ====================================================================
    srv.Post("/api/logs/level", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_log_level", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/voxel/batch — Place multiple voxels at once
    // Body: { "voxels": [{"x":0,"y":0,"z":0,"material":"stone"}, ...] }
    // ====================================================================
    srv.Post("/api/world/voxel/batch", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("place_voxels_batch", params, 30000); // long timeout for batches
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/templates — List available object templates
    // ====================================================================
    srv.Get("/api/templates", [this](const httplib::Request&, httplib::Response& res) {
        // This is a read-only query that gets processed on game loop
        json result = queueAndWait("list_templates", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/structure/build — Build a procedural structure
    // Body: { "type":"house", "position":{...}, "width":8, ... }
    // ====================================================================
    srv.Post("/api/structure/build", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            // F7.15: a furnished build (or one on the switched world) runs past the 5 s default; the response must
            // not be lost while the build completes anyway
            json result = queueAndWait("build_structure", params, 120000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/settlement/build — Compose a whole settlement (the engine drives
    // the layout, then queues one building build per plot).
    // PROGRAM MODE (preferred): { "era":"medieval", "tier":"hamlet|village|town|city",
    //         "seed":3, "position":{...}, "width":80, "depth":40, "terrain":bool,
    //         "density":1.0 }
    //   — morphology/palette/plot sizing come from resources/settlement_program.json
    //     (village = main-street burgage rows; unknown era/tier is a surfaced error).
    //   — density (0.5..2, clamped, echoed back in program.density): the settlement→city
    //     lever — tighter blocks/plots/setbacks + more buildings at >1 ("a very dense
    //     city"); 1.0 = legacy identity.
    // LEGACY: { "position":{...}, "width":52, "depth":36, "cols":2, "rows":2,
    //         "street_width":4, "setback":2, "min_building":8, "typology":"hall_house" }
    // ====================================================================
    srv.Post("/api/settlement/build", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("build_settlement", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // WorldForge — world-scale settlement/road planning (docs/WorldForge.md).
    // POST /api/worldforge/plan   {siteCount?, regionRadius?, minSpacing?, maxSpacing?,
    //                              sitePins?} — pure preview bake (no mutation); {} returns
    //                              the applied plan.
    // POST /api/worldforge/apply  {same params, force?} — persist into the world recipe
    //                              (world.db); refuses on a world with saved chunks unless
    //                              force. restart_required: streamed chunks pick the plan up
    //                              on the next project load.
    // GET  /api/worldforge/status — enabled/applied/plan_hash/site+road counts.
    // GET  /api/worldforge/map    — ASCII overview map (water/rivers/roads/sites).
    // ====================================================================
    srv.Post("/api/worldforge/plan", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("worldforge_plan", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });
    srv.Post("/api/worldforge/apply", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("worldforge_apply", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });
    srv.Post("/api/worldforge/build", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("worldforge_build", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });
    srv.Post("/api/worldforge/focus", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("worldforge_focus", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });
    srv.Get("/api/worldforge/status", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("worldforge_status", json::object());
        res.set_content(result.dump(), "application/json");
    });
    srv.Get("/api/worldforge/map", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("step")) params["step"] = std::stoi(req.get_param_value("step"));
        json result = queueAndWait("worldforge_map", params);
        res.set_content(result.dump(), "application/json");
    });
    // GET /api/debug/frame_trace — per-frame character/camera position ring (jitter hunts).
    srv.Get("/api/debug/frame_trace", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("frame_trace", json::object());
        res.set_content(result.dump(), "application/json");
    });
    // POST /api/debug/frame_trace {"since": frame, "timing": true} - WaterCore D9: per-frame time split (dt, API, water, GPU).
    srv.Post("/api/debug/frame_trace", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        try { if (!req.body.empty()) params = json::parse(req.body); } catch (...) {}
        json result = queueAndWait("frame_trace", params);
        res.set_content(result.dump(), "application/json");
    });
    // POST /api/ui/panel — toggle an editor panel: {"panel": "world_map", "visible": true}.
    srv.Post("/api/ui/panel", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("set_panel_visible", params);
            res.set_content(result.dump(), "application/json");
        } catch (const std::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", e.what()}}.dump(), "application/json");
        }
    });
    // GET /api/worldforge/minimap — render the biome-colored PNG world map (hillshade,
    // water, roads, bridges, site markers) and return its path. ?px= pixels (64-1024),
    // ?x=&z=&radius= world window (default: the full hydrology region), ?filename= .
    // Sampling is px^2 sampleSurface calls on the game loop — the 30 s window covers the
    // 1024px worst case on Release.
    srv.Get("/api/worldforge/minimap",
            [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("px")) params["px"] = std::stoi(req.get_param_value("px"));
        if (req.has_param("x")) params["x"] = std::stof(req.get_param_value("x"));
        if (req.has_param("z")) params["z"] = std::stof(req.get_param_value("z"));
        if (req.has_param("radius")) params["radius"] = std::stof(req.get_param_value("radius"));
        if (req.has_param("filename")) params["filename"] = req.get_param_value("filename");
        json result = queueAndWait("worldforge_minimap", params, 30000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/world/validate — Run geometric world-placement detectors over the
    // live realized world (placed fixtures + stamped voxels). Body: {} (no params).
    // Returns a ValidationReport (issues[] with code/message/where).
    // ====================================================================
    srv.Post("/api/world/validate", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("validate_world", params, 30000);   // heavy micro-scans
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/micro_cells — what occupies individual MICRO cells (1/9 m, world micro
    // coords = cube*9 + subcube*3 + microcube). Body: {"cells":[[x,y,z],...]} (<= 4096).
    // Returns {"cells":[{"x","y","z","material"|null,"level":"cube|subcube|microcube|air"}]}.
    // Read-only. scan_micro aggregates per CUBE, which cannot see a gap of a few micro
    // (KI-5i: a piece standing 1-7 micro off a wall).
    // ====================================================================
    // POST /api/debug/voxfound_preview — docs/VoxelFoundationPlan.md F2.2: draw an engine-generated area
    // at 1/8 m through the GPU face builder and voxel.frag. Body: see Application "voxfound_preview".
    srv.Post("/api/debug/voxfound_preview", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("voxfound_preview", params, 120000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/debug/voxfound_bodies -- docs/VoxelFoundationPlan.md F5.3: a lab rig broken, its loose pieces drawn
    // with one transform each. Body: see editor/src/VoxFoundBodiesLab.cpp.
    srv.Post("/api/debug/voxfound_bodies", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("voxfound_bodies", params, 120000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    srv.Post("/api/debug/micro_cells", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("micro_cells", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/scan_micro — Micro-resolution region scan (cube/subcube/
    // microcube materials per cube). Body: {x1,y1,z1,x2,y2,z2} in CUBE coords.
    // ====================================================================
    srv.Post("/api/world/scan_micro", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("scan_region_micro", params, 30000);   // micro-resolution scan
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/debug/body_boxes — every rigid body's collision boxes in WORLD
    // space + kinematic render transforms (physics-vs-render divergence tool).
    // ====================================================================
    srv.Get("/api/debug/body_boxes", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("debug_body_boxes", json::object(), 10000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/debug/physics_broadphase_stats — last-substep terrain-broadphase
    // cost (§15.5): grid_count, awake_boxes, query_aabb_calls, timing. Poll
    // while a coherent fragment is falling to confirm world-size-linear cost.
    // ====================================================================
    srv.Get("/api/debug/physics_broadphase_stats", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("physics_broadphase_stats", json::object(), 10000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/debug/occupancy_cell?x=&y=&z= — one cell's occupancy-grid masks
    // vs its actual chunk content (SubcubeCollisionPlan P1 audit instrument).
    // ====================================================================
    srv.Get("/api/debug/occupancy_cell", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("x")) params["x"] = std::stoi(req.get_param_value("x"));
        if (req.has_param("y")) params["y"] = std::stoi(req.get_param_value("y"));
        if (req.has_param("z")) params["z"] = std::stoi(req.get_param_value("z"));
        json result = queueAndWait("occupancy_cell", params, 10000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/debug/break_voxel {x,y,z, level, sub, micro} — the B-key break at a cell,
    // no cursor hover (DebrisInteractionPlan 1d test hook).
    // ====================================================================
    srv.Post("/api/debug/break_voxel", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json body = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("break_voxel", body, 10000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/occupancy_diff {x1,y1,z1,x2,y2,z2} (world cubes, <= 64^3) — store vs
    // physics grid vs packed pool at micro resolution (DebrisInteractionPlan 1c step 6).
    // ====================================================================
    srv.Post("/api/debug/occupancy_diff", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json body = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("occupancy_diff", body, 60000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/debug/chunk_faces?cx=&cy=&cz=[&x1=&y1=&z1=&x2=&y2=&z2=]
    // docs/GlassTransparency.md §7. A chunk's emitted faces expanded to COVERED UNIT FACES at
    // microcube resolution (graphics/FaceCoverage.h — the same decoder the unit tests use), so the
    // count does not depend on greedy merging. Optional world-CUBE box: count only faces whose
    // owning cell lies inside it. Read-only. Echoes the chunk and its rebuild counter so a caller
    // can tell whether a re-mesh has landed.
    // ====================================================================
    srv.Get("/api/debug/chunk_faces", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        for (const char* k : {"cx", "cy", "cz", "x1", "y1", "z1", "x2", "y2", "z2"})
            if (req.has_param(k)) params[k] = std::stoi(req.get_param_value(k));
        json result = queueAndWait("chunk_faces", params, 10000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/debug/light_occupancy[?x=&y=&z=] — the lighting rebuild's M1b instrument.
    // No args: pool health (resident chunks / mixed cells / words / DROPPED chunks).
    // With a cell: per-micro agreement between the GPU pool and Chunk::getOccupancyGrid().
    // ====================================================================
    srv.Get("/api/debug/light_occupancy", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("x")) params["x"] = std::stoi(req.get_param_value("x"));
        if (req.has_param("y")) params["y"] = std::stoi(req.get_param_value("y"));
        if (req.has_param("z")) params["z"] = std::stoi(req.get_param_value("z"));
        if (req.has_param("mixed_audit"))
            params["mixed_audit"] = std::stoi(req.get_param_value("mixed_audit"));
        for (const char* k : {"lx", "ly", "lz", "nx", "ny", "nz", "extent"})
            if (req.has_param(k)) params[k] = std::stof(req.get_param_value(k));
        // x/y/z as FLOATS when a visibility probe is requested (a surface point is not a cell).
        if (req.has_param("lx")) {
            for (const char* k : {"x", "y", "z"})
                if (req.has_param(k)) params[k] = std::stof(req.get_param_value(k));
        }
        if (req.has_param("trace"))
            params["trace"] = (req.get_param_value("trace") == "1" ||
                               req.get_param_value("trace") == "true");
        if (req.has_param("sky_probe")) {
            params["sky_probe"] = true;
            for (const char* k : {"x", "y", "z"})
                if (req.has_param(k)) params[k] = std::stof(req.get_param_value(k));
        }
        if (req.has_param("sky"))
            params["sky"] = (req.get_param_value("sky") == "1" ||
                             req.get_param_value("sky") == "true");
        json result = queueAndWait("light_occupancy", params, 30000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/structure/types — List available structure types
    // ====================================================================
    srv.Get("/api/structure/types", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("list_structure_types", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/structure/brief/schema — the engine-resident intake field schema
    // (the StructureBrief question bank). Single source of truth for ALL drivers
    // (in-engine wizard/CLI, the Claude /structure skill). See docs/structure-generation/StructureBrief.md.
    // ====================================================================
    srv.Get("/api/structure/brief/schema", [](const httplib::Request&, httplib::Response& res) {
        std::ifstream f("resources/structure_brief_schema.json");
        if (!f.is_open()) {
            res.status = 404;
            res.set_content(json({{"error", "structure_brief_schema.json not found"}}).dump(),
                            "application/json");
            return;
        }
        std::stringstream ss; ss << f.rdbuf();
        res.set_content(ss.str(), "application/json");   // passthrough (already the wire schema)
    });

    // ====================================================================
    // POST /api/structure/brief/validate — validate a filled StructureBrief
    // against the schema. Returns the ValidationReport + "buildable". The build
    // GATE is WARN-BUT-ALLOW: buildable=false means loud warnings, not a refusal.
    // Body: { "schema":"structure_brief/v1", "fields": { "<id>": {value, source, confirmed} } }
    // ====================================================================
    srv.Post("/api/structure/brief/validate", [](const httplib::Request& req, httplib::Response& res) {
        try {
            json body = json::parse(req.body);
            StructureBriefSchema schema;
            schema.loadFromFile("resources/structure_brief_schema.json");
            StructureBrief brief = StructureBrief::fromJson(body);
            ValidationReport report = StructureBriefValidator::validate(brief, schema);
            json out = report.toJson();
            out["buildable"] = report.ok();
            res.set_content(out.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json({{"error", "Invalid JSON"}, {"detail", e.what()}}).dump(),
                            "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/fill — Fill a 3D region with voxels
    // Body: { "x1":0,"y1":0,"z1":0, "x2":10,"y2":5,"z2":10, "material":"Stone" }
    // ====================================================================
    srv.Post("/api/world/fill", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            std::string asyncId = queueAsync("fill_region", params);
            json response = {{"status", "accepted"}, {"async_id", asyncId}, {"action", "fill_region"}};
            res.set_content(response.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/materials — List available material names
    // ====================================================================
    srv.Get("/api/materials", [this](const httplib::Request&, httplib::Response& res) {
        if (m_materialListHandler) {
            json result = m_materialListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Material list handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/materials/add — Add a new material at runtime
    // ====================================================================
    srv.Post("/api/materials/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("add_material", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/materials/remove — Remove a material at runtime
    // ====================================================================
    srv.Post("/api/materials/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_material", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/materials/save — Save materials.json to disk
    // ====================================================================
    srv.Post("/api/materials/save", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("save_materials", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/atlas/reload — Hot-reload the texture atlas
    // ====================================================================
    srv.Post("/api/atlas/reload", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("reload_atlas", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/world/chunks — Chunk information
    // ====================================================================
    // ?detail=1 adds the per-chunk list (origin + cube/sub/micro counts). It walks the chunk
    // vector, which streaming mutates, so it runs on the MAIN thread via the queued
    // get_chunk_info command; the summary below stays on the HTTP thread (sizes only).
    srv.Get("/api/world/chunks", [this](const httplib::Request& req, httplib::Response& res) {
        if (req.has_param("detail") && req.get_param_value("detail") == "1") {
            res.set_content(queueAndWait("get_chunk_info", json::object(), 30000).dump(),
                            "application/json");
            return;
        }
        if (m_chunkInfoHandler) {
            json result = m_chunkInfoHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Chunk info handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/world/scan — Scan a region for voxels
    // Query: ?x1=0&y1=0&z1=0&x2=10&y2=10&z2=10
    // ====================================================================
    srv.Get("/api/world/scan", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_regionScanHandler) {
            json err = {{"error", "Region scan handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        int x1 = 0, y1 = 0, z1 = 0, x2 = 0, y2 = 0, z2 = 0;
        if (req.has_param("x1")) x1 = std::stoi(req.get_param_value("x1"));
        if (req.has_param("y1")) y1 = std::stoi(req.get_param_value("y1"));
        if (req.has_param("z1")) z1 = std::stoi(req.get_param_value("z1"));
        if (req.has_param("x2")) x2 = std::stoi(req.get_param_value("x2"));
        if (req.has_param("y2")) y2 = std::stoi(req.get_param_value("y2"));
        if (req.has_param("z2")) z2 = std::stoi(req.get_param_value("z2"));
        json result = m_regionScanHandler(x1, y1, z1, x2, y2, z2);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/world/subcubes — Query all subcubes at a parent cube position
    // Query: ?x=16&y=17&z=8
    // ====================================================================
    srv.Get("/api/world/subcubes", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_subcubeQueryHandler) {
            json err = {{"error", "Subcube query handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        int x = 0, y = 0, z = 0;
        if (req.has_param("x")) x = std::stoi(req.get_param_value("x"));
        if (req.has_param("y")) y = std::stoi(req.get_param_value("y"));
        if (req.has_param("z")) z = std::stoi(req.get_param_value("z"));
        json result = m_subcubeQueryHandler(x, y, z);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/world/scan_detail — Scan region including subcubes
    // Query: ?x1=14&y1=16&z1=6&x2=18&y2=18&z2=12
    // ====================================================================
    srv.Get("/api/world/scan_detail", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_detailedRegionScanHandler) {
            json err = {{"error", "Detailed scan handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        int x1 = 0, y1 = 0, z1 = 0, x2 = 0, y2 = 0, z2 = 0;
        if (req.has_param("x1")) x1 = std::stoi(req.get_param_value("x1"));
        if (req.has_param("y1")) y1 = std::stoi(req.get_param_value("y1"));
        if (req.has_param("z1")) z1 = std::stoi(req.get_param_value("z1"));
        if (req.has_param("x2")) x2 = std::stoi(req.get_param_value("x2"));
        if (req.has_param("y2")) y2 = std::stoi(req.get_param_value("y2"));
        if (req.has_param("z2")) z2 = std::stoi(req.get_param_value("z2"));
        json result = m_detailedRegionScanHandler(x1, y1, z1, x2, y2, z2);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/debug/step_log — Step-up debug log from animated characters
    // ====================================================================
    srv.Get("/api/debug/step_log", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_stepDebugLogHandler) {
            json err = {{"error", "Step debug log handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        json result = m_stepDebugLogHandler();
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/debug/particle_timing — GPU particle physics timing stats
    // ====================================================================
    srv.Get("/api/debug/particle_timing", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_particleTimingHandler) {
            json err = {{"error", "Particle timing handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        json result = m_particleTimingHandler();
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/debug/particle_log — Start/stop GPU particle position logging
    // Body: { "action": "start" } or { "action": "stop" } or { "action": "status" }
    //   Optional for start: { "action": "start", "file": "particle_positions.csv" }
    // QUEUED to the main thread. It used to run on this HTTP thread, opening/closing the same
    // std::ofstream the main thread writes every frame: a stop/start mid-write hung this request
    // and, on the next debris spawn, the main thread with it (2026-10-05).
    // ====================================================================
    srv.Post("/api/debug/particle_log", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("particle_log", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/spawn_gpu_particle — Spawn a GPU-physics particle
    // Body: { "x":10, "y":20, "z":10, "material":"Stone",
    //         "velocity":{"x":0,"y":0,"z":0}, "count":1,
    //         "scale":1.0, "lifetime":30.0 }
    // ====================================================================
    srv.Post("/api/debug/spawn_gpu_particle", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_gpu_particle", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // Debris settling measurement (docs/DebrisSettlingPlan.md §3)
    // POST /api/debug/settle_probe {"op":"start"|"stop"|"status", "series":bool,
    //      "series_last":N, "csv":"path", start-only: "settle_window", "all_asleep_by",
    //      "max_rebounds_after", "max_injected_lift_after"}
    //   → per-tick energy / rebound / sleep / solver-failure analysis + SETTLES|FAILS verdict.
    // POST /api/debug/spawn_gpu_lattice {"x","y","z" (min corner; y = bottom face),
    //      "nx","ny","nz","scale","gap" (0 = touching),"spin","jitter","velocity",
    //      "material","lifetime","seed"}
    // ====================================================================
    // POST /api/debug/gpu_physics {"frozen":bool, "step":N} — hold the debris solver / advance
    //      exactly N ticks (exact-time captures; lifetimes do not drain while frozen).
    for (const char* action : {"settle_probe", "spawn_gpu_lattice", "gpu_physics", "gpu_kinematic_box",
                               "debris_events", "debris_gather",   // these two: DebrisInteractionPlan 6b
                               "gpu_bodies"}) {   // WaterCore 58.6: every live GPU body (pose, material) - read at an idle device
        const std::string route = std::string("/api/debug/") + action;
        const std::string act = action;
        srv.Post(route.c_str(), [this, act](const httplib::Request& req, httplib::Response& res) {
            try {
                json params = req.body.empty() ? json::object() : json::parse(req.body);
                json result = queueAndWait(act, params);
                res.set_content(result.dump(), "application/json");
            } catch (const json::exception& e) {
                json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
                res.status = 400;
                res.set_content(err.dump(), "application/json");
            }
        });
    }

    // ====================================================================
    // POST /api/debug/spawn_voxel_body — Spawn a VoxelDynamicsWorld body
    // Body: { "x":10, "y":20, "z":10, "scale":1.0, "mass":1.0,
    //         "restitution":0.2, "friction":0.6,
    //         "velocity":{"x":0,"y":0,"z":0}, "count":1 }
    // ====================================================================
    srv.Post("/api/debug/spawn_voxel_body", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_voxel_body", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/debug/clear_voxel_bodies — Remove all VoxelDynamicsWorld bodies
    // ====================================================================
    srv.Post("/api/debug/clear_voxel_bodies", [this](const httplib::Request& req, httplib::Response& res) {
        json result = queueAndWait("clear_voxel_bodies", {});
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/debug/engine_timing — Full engine frame timing stats
    // Returns: FPS, cpu/gpu frame time, physics time, draw calls,
    //          culling stats, active CPU/GPU body counts
    // ====================================================================
    srv.Get("/api/debug/engine_timing", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_engineTimingHandler) {
            json err = {{"error", "Engine timing handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        json result = m_engineTimingHandler();
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/debug/dynamic_stats — CPU dynamic objects + GPU debris counts
    // Returns: gpu_active, gpu_cap (CPU debris and cpu_dynamic deleted, DebrisInteractionPlan 1d)
    // ====================================================================
    srv.Get("/api/debug/dynamic_stats", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_dynamicStatsHandler) {
            json err = {{"error", "Dynamic stats handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        json result = m_dynamicStatsHandler();
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/debug/clear_dynamics — Remove all CPU dynamic objects + GPU debris
    // Returns: cpu_cleared, gpu_cleared
    // ====================================================================
    srv.Post("/api/debug/clear_dynamics", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json result = queueAndWait("clear_dynamics", json::object());
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // Water debug endpoints.
    //   POST /api/debug/water_stats  { ["x":N,"y":N,"z":N] }  (total + optional mass_at)
    // ====================================================================
    auto waterEndpoint = [this](const char* action) {
        return [this, action](const httplib::Request& req, httplib::Response& res) {
            try {
                json params = req.body.empty() ? json::object() : json::parse(req.body);
                json result = queueAndWait(action, params);
                res.set_content(result.dump(), "application/json");
            } catch (const json::exception& e) {
                json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
                res.status = 400;
                res.set_content(err.dump(), "application/json");
            }
        };
    };
    srv.Post("/api/debug/water_stats", waterEndpoint("water_stats"));
    srv.Post("/api/debug/set_sea_level",  waterEndpoint("set_sea_level"));
    srv.Post("/api/debug/water_table_level",    waterEndpoint("water_table_level"));
    srv.Post("/api/debug/water_waves",          waterEndpoint("water_waves"));
    srv.Post("/api/debug/water_look",           waterEndpoint("water_look"));   // v4 W1 probe
    srv.Post("/api/debug/water_ssr",            waterEndpoint("water_ssr"));    // v4 W4 toggle
    srv.Post("/api/debug/water_span_scan",      waterEndpoint("water_span_scan"));  // occupancy §5.2
    srv.Post("/api/debug/water_ground_sync",    waterEndpoint("water_ground_sync"));  // grounded grid (un-baked worlds)
    srv.Post("/api/debug/water_spans_stored",   waterEndpoint("water_spans_stored")); // chunk-resident span readback
    srv.Post("/api/debug/water_ledger",         waterEndpoint("water_ledger"));       // WaterCore Phase A: Σ mass by representation
    srv.Post("/api/debug/water_probe_rect",     waterEndpoint("water_probe_rect"));   // WaterCore Phase A: per-column surface + mass over a rect
    srv.Post("/api/debug/place_water_box",      waterEndpoint("place_water_box"));    // WaterCore Phase A: fill a box of cells in one command
    srv.Post("/api/debug/water_av_create",      waterEndpoint("water_av_create"));    // WaterCore Phase B: active volumes (docs/WaterCore.md sec. 15.4)
    srv.Post("/api/debug/water_av_destroy",     waterEndpoint("water_av_destroy"));
    srv.Post("/api/debug/water_av_step",        waterEndpoint("water_av_step"));
    srv.Post("/api/debug/water_av_list",        waterEndpoint("water_av_list"));
    srv.Post("/api/debug/water_av_units",       waterEndpoint("water_av_units"));   // 26.31 measurement: the unit map
    srv.Post("/api/debug/water_av_partial_wake", waterEndpoint("water_av_partial_wake"));   // 26.31
    srv.Post("/api/debug/water_av_kernel_timing", waterEndpoint("water_av_kernel_timing"));   // 26.31 measurement
    srv.Post("/api/debug/water_av_call_log", waterEndpoint("water_av_call_log"));   // D9 (WaterCore 53): the per-call log
    srv.Post("/api/debug/water_gpu_sync", waterEndpoint("water_gpu_sync"));         // direct graphics-submit wait probe
    srv.Post("/api/debug/water_av_debris_tiles", waterEndpoint("water_av_debris_tiles"));     // 27.21 the debris water tiles kept
    srv.Post("/api/debug/water_av_tall", waterEndpoint("water_av_tall"));                     // 27.22 tall cells: the band
    srv.Post("/api/debug/water_av_line_sweeps", waterEndpoint("water_av_line_sweeps"));       // 28 the zebra line sweeps
    srv.Post("/api/debug/water_av_reduce_cache", waterEndpoint("water_av_reduce_cache"));     // 27.23 W1e the rest sums by the awake water
    srv.Post("/api/debug/water_av_fixed_tick", waterEndpoint("water_av_fixed_tick"));         // 27.26 the fixed water tick
    srv.Post("/api/debug/water_av_host_phases", waterEndpoint("water_av_host_phases"));       // 27.28 the water's CPU by phase
    srv.Post("/api/debug/water_av_probe",       waterEndpoint("water_av_probe"));
    srv.Post("/api/debug/water_av_source",      waterEndpoint("water_av_source"));
    srv.Post("/api/debug/water_av_impulse",     waterEndpoint("water_av_impulse"));
    srv.Post("/api/debug/water_av_realtime",    waterEndpoint("water_av_realtime"));
    srv.Post("/api/debug/water_av_sleep",       waterEndpoint("water_av_sleep"));       // Phase D: write-back + free
    srv.Post("/api/debug/water_av_wake",        waterEndpoint("water_av_wake"));        // Phase D: flood over spans -> volume
    srv.Post("/api/debug/water_body_table",     waterEndpoint("water_body_table"));     // Phase D: Tier A records
    srv.Post("/api/debug/water_render_core",    waterEndpoint("water_render_core"));    // Phase F: mesh | cells | off
    srv.Post("/api/debug/water_shore",          waterEndpoint("water_shore"));          // Phase G: the shoreline band
    srv.Post("/api/debug/water_coupling",       waterEndpoint("water_coupling"));       // Phase E: coupling status + A/B
    srv.Post("/api/debug/water_av_watch",       waterEndpoint("water_av_watch"));       // 20: per-frame surface recorder
    srv.Post("/api/debug/water_wake_watch",     waterEndpoint("water_wake_watch"));     // measurement: frame-exact partial-wake state at points
    srv.Post("/api/debug/water_patch_trace",    waterEndpoint("water_patch_trace"));    // measurement: generated-patch preparation/contact timeline
    srv.Post("/api/debug/water_stage_watch",    waterEndpoint("water_stage_watch"));    // measurement: selected columns after each solver fill stage
    srv.Post("/api/debug/water_av_column",      waterEndpoint("water_av_column"));      // 26.13: the drawn surface at voxel columns (no read-back)
    srv.Post("/api/debug/water_av_river",       waterEndpoint("water_av_river"));       // 54 W5.1: the recorded river's current knobs
    srv.Post("/api/debug/water_av_river_reach", waterEndpoint("water_av_river_reach"));   // 54.2 W5.2: a simulated river reach
    srv.Post("/api/debug/water_av_river_follow", waterEndpoint("water_av_river_follow"));   // 54.3 W5.2b: a reach follows the viewer along a river
    srv.Post("/api/debug/water_av_shore_follow", waterEndpoint("water_av_shore_follow"));   // 55.4 W6.2a: a shore band follows the viewer along a beach
    srv.Post("/api/debug/water_sea_draw", waterEndpoint("water_sea_draw"));   // 55.5 W6.2b: the swell drawn on the record's sea
    srv.Post("/api/debug/water_query",          waterEndpoint("water_query"));          // 52 W4.1: what the readers of water read (bodies, camera)
    srv.Post("/api/debug/water_av_census",      waterEndpoint("water_av_census"));
    srv.Post("/api/debug/water_av_record_draw", waterEndpoint("water_av_record_draw")); // §27 W1a: recorded water drawn by the pond surface
    srv.Post("/api/debug/water_locality", waterEndpoint("water_locality")); // §40 (L1): the viewer distances every water system reads
    srv.Post("/api/debug/water_av_record_lake", waterEndpoint("water_av_record_lake"));   // 51 S2: a lake straight into the record (spans + one slept box)
    srv.Post("/api/debug/water_av_skin", waterEndpoint("water_av_skin"));   // 51.4 S3: the far skin (coarse fields beyond draw_m)
    srv.Post("/api/debug/water_av_record_tiles", waterEndpoint("water_av_record_tiles")); // §27 W1b: frozen tiles sleep into / wake from the record      // §27 W1: where a volume's water is (air / ground / unknown)
    srv.Post("/api/debug/water_surface_dump",   waterEndpoint("water_surface_dump"));
    srv.Post("/api/debug/water_edge_probe",     waterEndpoint("water_edge_probe"));     // 58.11: the water as drawn (volume / record + sea + edge lift) at points   // the surface field per sub-column over a rect (measurement)
    srv.Post("/api/debug/water_disturbance_scan", waterEndpoint("water_disturbance_scan")); // frame-exact debug-9 components in world coordinates
    srv.Post("/api/debug/water_jet_scan",      waterEndpoint("water_jet_scan"));       // 21.7 S1: per-frame detached-run recorder
    srv.Post("/api/debug/water_droplets",       waterEndpoint("water_droplets"));       // 21: droplet crown state + ledger
    srv.Post("/api/debug/water_ripples",        waterEndpoint("water_ripples"));        // 22: ripple layer state
    srv.Post("/api/debug/water_pond_friction",  waterEndpoint("water_pond_friction"));  // 24.7: pond friction half-life
    srv.Post("/api/debug/water_volume_correction", waterEndpoint("water_volume_correction"));
    srv.Post("/api/debug/water_av_manning", waterEndpoint("water_av_manning"));  // 26.24: a volume's bed roughness, live {id, n}  // 26.21: the air in moving water {time_s, band}
    srv.Post("/api/debug/water_transport",      waterEndpoint("water_transport"));      // 26.5: the fill transport A/B
    srv.Post("/api/debug/terrain_column",       waterEndpoint("terrain_column"));       // 25.22: one generated column (measurement)
    srv.Post("/api/debug/debris_position_log",  waterEndpoint("debris_position_log"));  // 25.26 K: debris drift (CSV)
    srv.Post("/api/debug/water_validate",       waterEndpoint("water_validate"));
    srv.Post("/api/debug/water_find_river",     waterEndpoint("water_find_river"));
    // Near-field probes (docs/archive/Water.md small-scale Phase 0.4).
    srv.Post("/api/debug/water_bake_info",      waterEndpoint("water_bake_info"));
    srv.Post("/api/debug/water_bodies",         waterEndpoint("water_bodies"));  // tangible-water A

    // ====================================================================
    // POST /api/world/clear — Clear all voxels in a region
    // Body: { "x1":0,"y1":0,"z1":0, "x2":10,"y2":5,"z2":10 }
    // ====================================================================
    srv.Post("/api/world/clear", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            std::string asyncId = queueAsync("clear_region", params);
            json response = {{"status", "accepted"}, {"async_id", asyncId}, {"action", "clear_region"}};
            res.set_content(response.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/clear_chunk — Instantly clear all voxels in a chunk
    // Body: { "x":0, "y":0, "z":0 }  (chunk coordinates, not world)
    // ====================================================================
    srv.Post("/api/world/clear_chunk", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("clear_chunk", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/rebuild_physics — Force rebuild physics collision
    // Body: { "chunk": {"x":0,"y":0,"z":0} }  (optional, rebuilds all if omitted)
    // ====================================================================
    srv.Post("/api/world/rebuild_physics", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::object();
            if (!req.body.empty()) params = json::parse(req.body);
            json result = queueAndWait("rebuild_physics", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/entities/clear — Remove all entities from the world
    // ====================================================================
    srv.Post("/api/entities/clear", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::object();
            json result = queueAndWait("clear_all_entities", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/game/reload — Destructive reload of game definition
    // Body: { "definition": "{...json string...}" }
    // ====================================================================
    srv.Post("/api/game/reload", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("reload_game_definition", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/world/terrain_height — Query surface Y at (x, z)
    // Query: ?x=16&z=16&max_y=255&min_y=0
    // ====================================================================
    // GET /api/world/island_check -- the last game-definition load's island check (floating template pieces), the
    // full list that the load log only summarises (feedback 2026-12-29 skytest)
    srv.Get("/api/world/island_check", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("island_check_report", json::object()).dump(), "application/json");
    });

    srv.Get("/api/world/terrain_height", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        // Metres; fractional values resolve to the 1/8 m voxel column that contains them (skytest 2026-12-27).
        try {
            if (req.has_param("x")) params["x"] = std::stod(req.get_param_value("x"));
            if (req.has_param("z")) params["z"] = std::stod(req.get_param_value("z"));
            if (req.has_param("max_y")) params["max_y"] = std::stod(req.get_param_value("max_y"));
            if (req.has_param("min_y")) params["min_y"] = std::stod(req.get_param_value("min_y"));
        } catch (const std::exception&) {
            res.set_content(json{{"error", "x, z, min_y and max_y must be numbers (metres)"}}.dump(), "application/json");
            return;
        }
        json result = queueAndWait("get_terrain_height", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/world/save — Save dirty chunks to database
    // Body: { "all": false }  (optional, default saves only dirty chunks)
    // ====================================================================
    srv.Post("/api/world/save", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::object();
            if (!req.body.empty()) {
                params = json::parse(req.body);
            }
            json result = queueAndWait("save_world", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // Scene Management API
    // ====================================================================

    // GET /api/scenes — List all scenes
    srv.Get("/api/scenes", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("list_scenes", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/scene/active — Get active scene info
    srv.Get("/api/scene/active", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_active_scene", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/scene/transition — Transition to a different scene
    srv.Post("/api/scene/transition", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("transition_scene", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/scene/add — Add a new scene definition
    srv.Post("/api/scene/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("add_scene", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/scene/remove — Remove a scene definition
    srv.Post("/api/scene/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_scene", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/scene/manifest/save — Save scene manifest to file
    srv.Post("/api/scene/manifest/save", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::object();
            if (!req.body.empty()) params = json::parse(req.body);
            json result = queueAndWait("save_scene_manifest", params, 10000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/scene/:id — Get a specific scene definition by ID
    srv.Get(R"(/api/scene/(\w[\w-]*))", [this](const httplib::Request& req, httplib::Response& res) {
        json params = {{"scene_id", req.matches[1]}};
        json result = queueAndWait("get_scene", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/scene/update — Update fields of an existing scene definition
    srv.Post("/api/scene/update", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("update_scene", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ── Game Menu Element API ──────────────────────────────────────────────

    // GET /api/menu/element/:id — Get a named menu element's JSON definition
    srv.Get(R"(/api/menu/element/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        json params = {{"id", req.matches[1].str()}};
        json result = queueAndWait("get_menu_element", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/menu/element/set — Override visible / text / color on a named element
    srv.Post("/api/menu/element/set", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_menu_element", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/menu/element/add — Add a new element to a panel
    srv.Post("/api/menu/element/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("add_menu_element", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/menu/element/remove — Remove a named element
    srv.Post("/api/menu/element/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_menu_element", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/menu/submenu/open — Push a submenu panel onto the stack
    srv.Post("/api/menu/submenu/open", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("open_menu_submenu", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/menu/submenu/close — Pop the current submenu
    srv.Post("/api/menu/submenu/close", [this](const httplib::Request& req, httplib::Response& res) {
        json result = queueAndWait("close_menu_submenu", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // Dynamic Furniture API
    // ====================================================================

    // POST /api/furniture/activate — Activate a placed object as dynamic furniture
    srv.Post("/api/furniture/activate", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("activate_furniture", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/furniture/deactivate — Deactivate dynamic furniture back to static
    srv.Post("/api/furniture/deactivate", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("deactivate_furniture", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/furniture/list — List all active dynamic furniture
    srv.Get("/api/furniture/list", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("list_dynamic_furniture", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/furniture/shatter — Shatter dynamic furniture into fragments
    srv.Post("/api/furniture/shatter", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("shatter_furniture", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/events — Poll game events (cursor-based)
    // Query: ?since=42  (returns events with id > 42)
    // ====================================================================
    srv.Get("/api/events", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_eventPollHandler) {
            json err = {{"error", "Event poll handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
            return;
        }
        uint64_t sinceId = 0;
        if (req.has_param("since")) {
            sinceId = std::stoull(req.get_param_value("since"));
        }
        json result = m_eventPollHandler(sinceId);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/entity/update — Update entity properties
    // Body: { "id":"npc_01", "position":{"x":0,"y":0,"z":0},
    //         "rotation":{"w":1,"x":0,"y":0,"z":0},
    //         "scale":{"x":1,"y":1,"z":1},
    //         "debugColor":{"r":1,"g":0,"b":0,"a":1} }
    // ====================================================================
    srv.Post("/api/entity/update", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("update_entity", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/snapshot/create — Create a named snapshot of a region
    // Body: { "name":"before_castle", "x1":0,"y1":0,"z1":0, "x2":31,"y2":31,"z2":31 }
    // ====================================================================
    srv.Post("/api/snapshot/create", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("create_snapshot", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/snapshot/restore — Restore a named snapshot (undo)
    // Body: { "name":"before_castle" }
    // ====================================================================
    srv.Post("/api/snapshot/restore", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("restore_snapshot", params, 60000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // DELETE /api/snapshot — Delete a named snapshot
    // Body: { "name":"before_castle" }
    // ====================================================================
    srv.Post("/api/snapshot/delete", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("delete_snapshot", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/snapshots — List all snapshots (read-only, no voxel data)
    // ====================================================================
    srv.Get("/api/snapshots", [this](const httplib::Request&, httplib::Response& res) {
        if (m_snapshotListHandler) {
            json result = m_snapshotListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Snapshot list handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // Durable, bounds-scoped VoxFound room patch transactions. Preview edits
    // remain in memory until commit; rollback points survive editor restarts.
    auto patchPost = [this, &srv](const char* route, const char* action, int timeoutMs) {
        srv.Post(route, [this, action, timeoutMs](const httplib::Request& req, httplib::Response& res) {
            try {
                json params = req.body.empty() ? json::object() : json::parse(req.body);
                res.set_content(queueAndWait(action, params, timeoutMs).dump(), "application/json");
            } catch (const json::exception& e) {
                res.status = 400;
                res.set_content(json({{"error", "Invalid JSON"}, {"detail", e.what()}}).dump(),
                                "application/json");
            }
        });
    };
    patchPost("/api/world/patch/begin", "patch_begin", 60000);
    patchPost("/api/world/patch/apply", "patch_apply", 60000);
    patchPost("/api/world/patch/status", "patch_status", 30000);
    patchPost("/api/world/patch/commit", "patch_commit", 60000);
    patchPost("/api/world/patch/rollback", "patch_rollback", 60000);
    srv.Get("/api/world/patches", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("patch_list", json::object(), 30000).dump(), "application/json");
    });

    // ====================================================================
    // POST /api/undo — Undo the last destructive operation
    // ====================================================================
    srv.Post("/api/undo", [this](const httplib::Request&, httplib::Response& res) {
        json params = json::object();
        json result = queueAndWait("undo", params, 60000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/redo — Redo the last undone operation
    // ====================================================================
    srv.Post("/api/redo", [this](const httplib::Request&, httplib::Response& res) {
        json params = json::object();
        json result = queueAndWait("redo", params, 60000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/undo/status — Get undo/redo stack status
    // ====================================================================
    srv.Get("/api/undo/status", [this](const httplib::Request&, httplib::Response& res) {
        json params = json::object();
        json result = queueAndWait("get_undo_status", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/placed_objects — List all placed objects
    // ====================================================================
    srv.Get("/api/placed_objects", [this](const httplib::Request&, httplib::Response& res) {
        json params = json::object();
        json result = queueAndWait("list_placed_objects", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/placed_object — Get a placed object by ID
    // Query: ?id=test_chair_1
    // ====================================================================
    srv.Get("/api/placed_object", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("id")) params["id"] = req.get_param_value("id");
        json result = queueAndWait("get_placed_object", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/placed_object/remove — Remove a placed object
    // Body: { "id": "test_chair_1" }
    // ====================================================================
    srv.Post("/api/placed_object/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_placed_object", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/placed_objects/validate — Ghost detection: structure records whose
    // bounding box holds ZERO voxels (record persisted without its voxels — the old
    // eager-save bug). Body: { "repair": true } removes the ghosts.
    // ====================================================================
    srv.Post("/api/placed_objects/validate", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("validate_placed_objects", params, 60000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/placed_object/move — Move a placed object to a new position
    // Body: { "id": "test_chair_1", "position": {"x":10,"y":17,"z":20} }
    // ====================================================================
    srv.Post("/api/placed_object/move", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("move_placed_object", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/placed_object/rotate — Rotate a placed object
    // Body: { "id": "test_chair_1", "rotation": 90 }
    // ====================================================================
    srv.Post("/api/placed_object/rotate", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("rotate_placed_object", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/placed_objects/at — Find objects at a world position
    // Query: ?x=10&y=17&z=20
    // ====================================================================
    srv.Get("/api/placed_objects/at", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("x")) params["x"] = std::stoi(req.get_param_value("x"));
        if (req.has_param("y")) params["y"] = std::stoi(req.get_param_value("y"));
        if (req.has_param("z")) params["z"] = std::stoi(req.get_param_value("z"));
        json result = queueAndWait("get_objects_at", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/placed_object/set_parent — Set parent of a placed object
    // Body: { "id": "chair_1", "parent_id": "tavern_1" }
    // ====================================================================
    srv.Post("/api/placed_object/set_parent", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_parent_object", params);
            res.set_content(result.dump(), "application/json");
        } catch (const std::exception& e) {
            res.set_content(json({{"error", e.what()}}).dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/placed_object/children — Get direct children of an object
    // Query: ?id=tavern_1
    // ====================================================================
    srv.Get("/api/placed_object/children", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("id")) params["id"] = req.get_param_value("id");
        json result = queueAndWait("get_children_objects", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/placed_object/tree — Get full tree rooted at an object
    // Query: ?id=tavern_1
    // ====================================================================
    srv.Get("/api/placed_object/tree", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("id")) params["id"] = req.get_param_value("id");
        json result = queueAndWait("get_object_tree", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // Interaction: sit / stand-up / profile CRUD
    // ====================================================================

    // POST /api/interaction/sit
    // Body: { "entity_id": "player", "object_id": "chair_wood_1", "point_id": "seat_0" }
    srv.Post("/api/interaction/sit", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("sit_character", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/interaction/stand_up
    // Body: { "entity_id": "player" }
    srv.Post("/api/interaction/stand_up", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("stand_up_character", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // Character motion trace — per-frame worldPosition recording for the
    // interaction pipeline. Used to detect engine-side slides/teleports.
    // ====================================================================

    // POST /api/character/motion_trace/clear
    // Body: { "entity_id": "player", "capacity": 1024 (optional) }
    srv.Post("/api/character/motion_trace/clear", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("character_motion_trace_clear", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/character/motion_trace?entity_id=player
    srv.Get("/api/character/motion_trace", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("entity_id")) params["entity_id"] = req.get_param_value("entity_id");
        else if (req.has_param("id"))   params["entity_id"] = req.get_param_value("id");
        json result = queueAndWait("character_motion_trace_dump", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/interaction/profile — Create or overwrite a calibration profile
    // Body: { "archetype": "humanoid_normal", "template_name": "chair_wood",
    //         "point_id": "seat_0", "sitting_idle_offset": [0,0.1,0], ... }
    srv.Post("/api/interaction/profile", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_interaction_profile", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/interaction/profile?archetype=humanoid_normal&template_name=chair_wood&point_id=seat_0&character_id=giant
    // Optional `character_id` resolves to the per-character override on top of the
    // base profile; omit it (or pass empty) to get the base profile directly.
    srv.Get("/api/interaction/profile", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["archetype"]     = req.has_param("archetype")     ? req.get_param_value("archetype")     : "humanoid_normal";
        params["template_name"] = req.has_param("template_name") ? req.get_param_value("template_name") : "";
        params["point_id"]      = req.has_param("point_id")      ? req.get_param_value("point_id")      : "seat_0";
        params["character_id"]  = req.has_param("character_id")  ? req.get_param_value("character_id")  : "";
        json result = queueAndWait("get_interaction_profile", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/interaction/ie/sit — Trigger Sit Down preview in interaction editor
    srv.Post("/api/interaction/ie/sit", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("ie_sit_preview", {});
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/interaction/ie/stand — Reset/Stand Up preview in interaction editor
    srv.Post("/api/interaction/ie/stand", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("ie_stand_preview", {});
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/interaction/ie/state — Get current preview state in interaction editor
    srv.Get("/api/interaction/ie/state", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("ie_preview_state", {});
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/interaction/ie/validate — Bone-vs-voxel AABB intersection check for current IE pose
    srv.Get("/api/interaction/ie/validate", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("validate_ie_pose", {});
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/interaction/ie/seek — Pause the IE character at a specific clip and normalized time (0-1)
    // Body: { "clip_name": "stand_to_sit", "normalized_time": 0.5 }
    srv.Post("/api/interaction/ie/seek", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        try { params = json::parse(req.body); } catch (...) {}
        json result = queueAndWait("ie_seek_animation", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/interaction/ie/resume — Resume animation playback after a seek/pause
    srv.Post("/api/interaction/ie/resume", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("ie_resume_animation", {});
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/interaction/ie/validate_animation — Multi-frame bone-vs-voxel check across all sitting clips
    // Query param: samples (default 30) — number of time samples per clip
    srv.Get("/api/interaction/ie/validate_animation", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["samples"] = req.has_param("samples") ? std::stoi(req.get_param_value("samples")) : 30;
        json result = queueAndWait("validate_ie_animation", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/interaction/ie/telemetry — Rich per-frame state for the interaction pipeline.
    // Query: ?clip=<name>&t=<normalized 0..1>&include_bones=1
    // If clip+t omitted, returns current live state. If clip+t provided, samples
    // bone poses at that frame WITHOUT disturbing live playback.
    // Response includes: world_pos, seat_anchor, character facing, centroid,
    // per-bone AABBs + overlap classification + signed distance to nearest asset
    // surface, foot grounding (down-raycast).
    srv.Get("/api/interaction/ie/telemetry", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        if (req.has_param("clip"))           params["clip"]           = req.get_param_value("clip");
        if (req.has_param("t"))              params["t"]              = std::stof(req.get_param_value("t"));
        if (req.has_param("include_bones"))  params["include_bones"]  = req.get_param_value("include_bones") != "0";
        else                                  params["include_bones"]  = true;
        json result = queueAndWait("ie_telemetry", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/character/design_constraints — Return furniture sizing targets for a character archetype
    // Query param: archetype (default: humanoid_normal)
    srv.Get("/api/character/design_constraints", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        params["archetype"] = req.has_param("archetype") ? req.get_param_value("archetype") : "humanoid_normal";
        json result = queueAndWait("get_character_design_constraints", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/character/metrics — Compute structured anatomical metrics for the
    // currently-loaded character (IE mode uses m_ieChar; project mode uses the
    // player). Used by the interaction pipeline to author per-character profile
    // offsets and run compatibility checks against assets.
    // Returns total height, hip/eye height, leg/arm reach, shoulder/hip width,
    // sitting height (sampled from sitting_idle), and per-bone bind-pose extents.
    srv.Get("/api/character/metrics", [this](const httplib::Request& req, httplib::Response& res) {
        json result = queueAndWait("compute_character_metrics", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/character/contact — Return the kinematic character's voxel
    // contact snapshot: ground, near-edge direction, forward face, climb
    // classification, push handle. Used by the edge/push/pull/climb plan
    // (Phase M1+) for testing and visualization.
    // Query: entity_id (optional; defaults to active animated character).
    srv.Get("/api/character/contact", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        if (req.has_param("entity_id")) params["entity_id"] = req.get_param_value("entity_id");
        json result = queueAndWait("get_character_contact", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/character/teeter_blend — Toggle Phase M2 edge-teeter pose
    // blend on the active animated character. Default off.
    // Body: { "enabled": bool, "entity_id"?: "..." }
    // Returns: { success, enabled, amount, dir_xz: [x, z] }
    srv.Post("/api/character/teeter_blend", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_teeter_blend", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // GET /api/character/teeter_blend — Read current teeter state.
    srv.Get("/api/character/teeter_blend", [this](const httplib::Request& req, httplib::Response& res) {
        json params;
        if (req.has_param("entity_id")) params["entity_id"] = req.get_param_value("entity_id");
        json result = queueAndWait("get_teeter_blend", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/character/spawn_for_test — Rebuild the active animated character
    // with a morphology preset (CharacterAppearance JSON). Used by the
    // interaction pipeline to fan out the (character × asset) matrix without
    // authoring per-morphology .anim files.
    // Body: { "appearance": { heightScale, bulkScale, ... } }
    // Returns: { success, appearance_applied, metrics: { ... } }
    srv.Post("/api/character/spawn_for_test", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_for_test", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/character/request_jump — Set jumpRequested=true on the active
    // animated character. Used by the FSM-wire smoke (Phase M5/M6 integration)
    // to confirm a player-style jump near a LedgeUp triggers an auto-mantle.
    // Body: { "entity_id"?: "..." }
    // Returns: { success, jump_requested: true }
    srv.Post("/api/character/request_jump", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params;
            if (!req.body.empty()) params = json::parse(req.body);
            json result = queueAndWait("request_jump", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/character/player_state — Player kinematic state for gameplay /
    // win-condition detection (pairs with the player_jumped / player_landed
    // events in /api/events/poll).
    // Returns: { success, position{x,y,z}, velocity{x,y,z}, grounded, state }
    srv.Post("/api/character/player_state", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params;
            if (!req.body.empty()) params = json::parse(req.body);
            json result = queueAndWait("get_player_state", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // --- Declarative when/then triggers (data-driven win conditions) ---------
    // POST /api/triggers/add — Body: { id?, when:{event,...}, then:[{type,...}], once? }
    // GET  /api/triggers     — List triggers
    // POST /api/triggers/remove — Body: { id }
    srv.Post("/api/triggers/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params;
            if (!req.body.empty()) params = json::parse(req.body);
            json result = queueAndWait("add_trigger", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });
    srv.Get("/api/triggers", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("list_triggers", json::object());
        res.set_content(result.dump(), "application/json");
    });
    srv.Post("/api/triggers/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params;
            if (!req.body.empty()) params = json::parse(req.body);
            json result = queueAndWait("remove_trigger", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });
    // POST /api/triggers/fire — fire a trigger on demand (test win/lose wiring).
    // Body: { "id": "win" }  OR  { "event": "player_jumped", "data": {} }
    srv.Post("/api/triggers/fire", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params;
            if (!req.body.empty()) params = json::parse(req.body);
            json result = queueAndWait("fire_trigger", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });
    // GET /api/screen/state — synthesized current screen state (playing/paused/
    // menu/cutscene/loading) + scene id/type + visible menus. Lets an agent
    // observe the result of a win/lose trigger without a human at the screen.
    srv.Get("/api/screen/state", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_screen_state", json::object());
        res.set_content(result.dump(), "application/json");
    });
    // POST /api/screen/action {action:start|pause|resume|menu|settings|inventory}
    // Semantic control for the built-in GameScreen shell (including ImGui
    // menus, which are intentionally outside UISystem::injectClick).
    srv.Post("/api/screen/action", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("screen_action", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/can_interact — Read-only compatibility query.
    // Body: { "entity_id": "...", "object_id": "...", "point_id": "seat_0", "kind": "sit" }
    // Returns: { success, can_interact, kind, compatibility_issues: [...], reason? }
    // The pipeline uses this to enumerate (character × asset) matrices without
    // executing the animation. `sit_character` itself enforces the same gate.
    srv.Post("/api/interaction/can_interact", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("can_interact", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/find_seat — "Find me a seat that fits."
    // Body: { "entity_id": "...", "radius": 30.0, "position": {x,y,z}? }
    // Returns nearest-first list of FREE seat points the character passes the
    // fit gate on: { success, count, seats: [{object_id, point_id,
    // template_name, distance, seat_world_pos}] }. Uncharacterized seats are
    // excluded (deny-on-missing, matches the sit gate).
    srv.Post("/api/interaction/find_seat", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("find_fitting_seat", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/force_interact — Scripted/cutscene path.
    // Body: { "entity_id": "...", "object_id": "...", "point_id": "seat_0" }
    // Bypasses the compatibility gate (use for cutscenes / mocap capture /
    // pipeline tooling). Today only seat points are supported; other point
    // types return an error. The caller owns visual consequences.
    srv.Post("/api/interaction/force_interact", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("force_interact", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/try_pivot — Phase D.
    // Body: { "object_id": "<placed_id>", "part_index": 0,
    //         "angle_deg": 90.0, "speed_deg": 180.0 }
    // Drives the KinematicAnimator for the part registered against the
    // object. No character animation runs until the Mixamo reach clip is
    // wired into the sit-style dispatch; the object swings while the
    // character stands still.
    srv.Post("/api/interaction/try_pivot", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("try_pivot", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/try_slide — Phase H. Mirrors try_pivot but
    // drives a translation along the part's slideDirLocal axis.
    // Body: { "object_id", "part_index", "offset_m", "speed_mps",
    //         "character_id", "clip" }
    srv.Post("/api/interaction/try_slide", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("try_slide", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/try_pull — Phase M4. Pull a kinematic part by
    // total_offset_m along its slide axis. Plays the pull clip on the
    // character — coupled motion since both are driven by speed_mps.
    // Body: { "object_id", "part_index"?, "total_offset_m", "speed_mps"?,
    //         "character_id"?, "clip"?: "pull" }
    srv.Post("/api/interaction/try_pull", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("try_pull", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/try_climb_up — Phase M5. Begin a ledge mantle
    // from the character's current position to (climb.anchor_xz, climb.top_y)
    // when contact.climb.kind == ledge_up. Plays the climb_ladder_start clip.
    // Body: { "character_id"?, "duration"?: float (default 0.7s),
    //         "clip"?: "climb_ladder_start" }
    // Returns: { success, started, start: [x,y,z], end: [x,y,z],
    //            duration, climb_kind, clip_played }
    srv.Post("/api/interaction/try_climb_up", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("try_climb_up", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/try_climb_down — Phase M6. Begin a step-down
    // mantle when contact.climb.kind == ledge_down. The mantle is driven by
    // the same timeline as try_climb_up, with direction-aware easing (Y
    // back-loaded so the character steps out before dropping).
    // Body: { "character_id"?, "duration"?: float (default 0.5s),
    //         "clip"?: "step_down", "start"?: [x,y,z], "end"?: [x,y,z] }
    srv.Post("/api/interaction/try_climb_down", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("try_climb_down", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/ladder/start — Phase M7. Begin a ladder climb.
    // Body: { "character_id"?, "rail_x", "rail_z", "top_y", "bottom_y",
    //         "speed"?: float (default 1.5 m/s) }
    srv.Post("/api/interaction/ladder/start", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("ladder_start", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/ladder/input — Drive the active ladder climb.
    // Body: { "character_id"?, "vertical": -1..1 }
    srv.Post("/api/interaction/ladder/input", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("ladder_input", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // POST /api/interaction/ladder/end — Release the ladder.
    srv.Post("/api/interaction/ladder/end", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("ladder_end", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", std::string("Invalid JSON: ") + e.what()}}.dump(),
                            "application/json");
        }
    });

    // ====================================================================
    // POST /api/door/register — Register a placed object as a door
    // Body: { "placed_object_id": "door_wood_1", "template_name": "door_wood",
    //         "base_rotation": 0, "open_angle": 90, "swing_speed": 120,
    //         "hinge": { "x": 10, "y": 16, "z": 20 } }
    // ====================================================================
    srv.Post("/api/door/register", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("register_door", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/door/toggle — Toggle a door open/closed
    // Body: { "placed_object_id": "door_wood_1" }
    // ====================================================================
    srv.Post("/api/door/toggle", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("toggle_door", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/door/open — Open a door
    // Body: { "placed_object_id": "door_wood_1" }
    // ====================================================================
    srv.Post("/api/door/open", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("open_door", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/door/close — Close a door
    // Body: { "placed_object_id": "door_wood_1" }
    // ====================================================================
    srv.Post("/api/door/close", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("close_door", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // Render-only decals (core/Decals.h): GET /api/decals, POST /api/decals/add {decal}, POST /api/decals/remove {id}
    // ====================================================================
    // Full-screen video (core/VideoPlayback.h): GET /api/video, POST /api/video/{play|stop|skip}
    srv.Get("/api/video", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("video_state", json::object()).dump(), "application/json");
    });
    srv.Post(R"(/api/video/(play|stop|skip|autoskip))", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::object();
        if (!req.body.empty()) {
            try { body = json::parse(req.body); } catch (const std::exception& e) {
                res.status = 400;
                res.set_content(json{{"error", std::string("bad JSON: ") + e.what()}}.dump(), "application/json");
                return;
            }
        }
        body["op"] = req.matches[1].str();
        res.set_content(queueAndWait("video_control", body).dump(), "application/json");
    });
    srv.Get("/api/subtitle", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("subtitle_state", json::object()).dump(), "application/json");
    });
    srv.Post("/api/paths/control", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        try { if (!req.body.empty()) params = json::parse(req.body); } catch (...) {}
        res.set_content(queueAndWait("path_control", params).dump(), "application/json");
    });
    // A path's static-world clearance (core/PathClearance.h): a move_along_path action + body {radius, min_y, max_y,
    // offset?} + sample_hz -> time ranges and objects the body would hit. Nothing moves.
    srv.Post("/api/paths/clearance", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        try { if (!req.body.empty()) params = json::parse(req.body); } catch (...) {
            res.status = 400;
            res.set_content(json({{"success", false}, {"error", "Invalid JSON"}}).dump(), "application/json");
            return;
        }
        res.set_content(queueAndWait("path_clearance", params).dump(), "application/json");
    });
    srv.Get("/api/paths", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("list_paths", json::object()).dump(), "application/json");
    });
    srv.Get("/api/decals", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("list_decals", json::object()).dump(), "application/json");
    });
    srv.Post(R"(/api/decals/(add|remove))", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            res.set_content(queueAndWait(req.matches[1].str() + "_decal", params).dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json({{"error", "Invalid JSON"}, {"detail", e.what()}}).dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/doors — List all registered doors
    // ====================================================================
    srv.Get("/api/doors", [this](const httplib::Request&, httplib::Response& res) {
        json params = json::object();
        json result = queueAndWait("list_doors", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/door/lock — Lock/unlock a door
    // Body: { "placed_object_id": "door_wood_1", "locked": true, "key_item_id": "" }
    // ====================================================================
    srv.Post("/api/door/lock", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_door_lock", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/door/unregister — Remove door registration (re-bake as static)
    // Body: { "placed_object_id": "door_wood_1" }
    // ====================================================================
    srv.Post("/api/door/unregister", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("unregister_door", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/debug/interaction — Query current interaction manager state
    // ====================================================================
    srv.Get("/api/debug/interaction", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("query_interaction", {});
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/interact — Trigger interactWithNPC() from API (bypasses keyboard)
    // ====================================================================
    srv.Post("/api/interact", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("trigger_interact", {});
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/clipboard/copy — Copy a region into the clipboard
    // Body: { "x1":0,"y1":0,"z1":0, "x2":15,"y2":15,"z2":15 }
    // ====================================================================
    srv.Post("/api/clipboard/copy", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("copy_region", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/clipboard/paste — Paste clipboard at a new position
    // Body: { "x":50,"y":0,"z":50, "rotate":0 }
    // rotate: 0, 90, 180, 270 degrees clockwise around Y
    // ====================================================================
    srv.Post("/api/clipboard/paste", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("paste_region", params, 60000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GET /api/clipboard — Get clipboard info (read-only)
    // ====================================================================
    srv.Get("/api/clipboard", [this](const httplib::Request&, httplib::Response& res) {
        if (m_clipboardInfoHandler) {
            json result = m_clipboardInfoHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Clipboard info handler not configured"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/generate — Generate terrain for chunk(s)
    // Body: { "type":"Perlin", "seed":42,
    //         "chunks":[{"x":0,"y":0,"z":0}],
    //         "params":{"heightScale":16, "frequency":0.05} }
    // OR:   { "type":"Mountains", "seed":42,
    //         "from":{"x":0,"y":0,"z":0}, "to":{"x":2,"y":0,"z":2} }
    // Returns: { "status": "accepted", "async_id": "123" }
    // Poll GET /api/async/123 for result
    // ====================================================================
    srv.Post("/api/world/generate", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            std::string asyncId = queueAsync("generate_world", params);
            json response = {{"status", "accepted"}, {"async_id", asyncId}, {"action", "generate_world"}};
            res.set_content(response.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/world/move_region — Move a region to a new position
    // Body: { "x1":0,"y1":0,"z1":0, "x2":5,"y2":5,"z2":5,
    //         "dx":10,"dy":0,"dz":10, "rotate":90 }
    // ====================================================================
    srv.Post("/api/world/move_region", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("move_region", params, 60000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // POST /api/template/save — Save a region as a reusable template
    // Body: { "name":"my_tower", "x1":0,"y1":0,"z1":0, "x2":10,"y2":20,"z2":10 }
    // ====================================================================
    srv.Post("/api/template/save", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("save_template", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // NPC MANAGEMENT
    // ====================================================================

    // POST /api/npc/spawn — Spawn an NPC
    srv.Post("/api/npc/spawn", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_npc", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/encounter/spawn — Spawn a D&D encounter: a list of monster
    // stat-block ids, each resolved to its visual binding and spawned as a
    // hostile Combat NPC sharing one faction.
    srv.Post("/api/encounter/spawn", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_encounter", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ── Bestiary Hall ────────────────────────────────────────────────────
    // The demo stage that shows every creature rig at once. Exposed over HTTP
    // (not just the panel) so a harness can stage it, walk the roster, drive
    // each clip and screenshot the result without a human clicking anything.

    // GET /api/bestiary/list — roster + staged state + per-rig clip support
    srv.Get("/api/bestiary/list", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("bestiary_list", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/bestiary/stage — stage (or re-stage) the whole hall
    srv.Post("/api/bestiary/stage", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("bestiary_stage", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/bestiary/select — {"rig":"forge_hydra"} ("" clears); ghosts the rest
    srv.Post("/api/bestiary/select", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("bestiary_select", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/bestiary/play — {"state":"Attack","all":true}
    srv.Post("/api/bestiary/play", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("bestiary_play", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/npc/remove — Remove an NPC
    srv.Post("/api/npc/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_npc", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/npcs — List all NPCs
    srv.Get("/api/npcs", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("list_npcs", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/behavior — Set NPC behavior
    srv.Post("/api/npc/behavior", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_npc_behavior", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/npc/appearance?name=... — Get NPC appearance
    srv.Get("/api/npc/appearance", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("name")) params["name"] = req.get_param_value("name");
        json result = queueAndWait("get_npc_appearance", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/appearance — Set NPC appearance
    srv.Post("/api/npc/appearance", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_npc_appearance", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // DIALOGUE & SPEECH BUBBLES
    // ====================================================================

    // POST /api/npc/dialogue — Set dialogue tree on an NPC
    srv.Post("/api/npc/dialogue", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_npc_dialogue", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/dialogue/interact — Interact with an NPC (like pressing E near them)
    srv.Post("/api/dialogue/interact", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("interact_npc", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/dialogue/start — Start a dialogue conversation
    srv.Post("/api/dialogue/start", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("start_dialogue", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/dialogue/end — End active dialogue
    srv.Post("/api/dialogue/end", [this](const httplib::Request& req, httplib::Response& res) {
        json result = queueAndWait("end_dialogue", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/speech/say — Create a speech bubble above an entity
    srv.Post("/api/speech/say", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("say_bubble", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/dialogue/state — Get current dialogue conversation state
    srv.Get("/api/dialogue/state", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_dialogue_state", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/dialogue/load — Load a dialogue file from resources/dialogues/
    srv.Post("/api/dialogue/load", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("load_dialogue_file", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/dialogue/files — List available dialogue files
    srv.Get("/api/dialogue/files", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("list_dialogue_files", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/dialogue/advance — Advance dialogue (skip typewriter or next node)
    srv.Post("/api/dialogue/advance", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("advance_dialogue", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/dialogue/choice — Select a dialogue choice
    srv.Post("/api/dialogue/choice", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("select_dialogue_choice", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ========================================================================
    // Story System Routes
    // ========================================================================

    // GET /api/story/state — Full story engine state (saveState)
    srv.Get("/api/story/state", [this](const httplib::Request&, httplib::Response& res) {
        if (m_storyStateHandler) {
            json result = m_storyStateHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Story system not available"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/story/characters — List all story character IDs
    srv.Get("/api/story/characters", [this](const httplib::Request&, httplib::Response& res) {
        if (m_storyCharacterListHandler) {
            json result = m_storyCharacterListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Story system not available"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/story/character/:id — Get character detail by ID
    srv.Get(R"(/api/story/character/(\w+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (m_storyCharacterDetailHandler) {
            std::string id = req.matches[1];
            json result = m_storyCharacterDetailHandler(id);
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Story system not available"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/story/arcs — List all story arcs
    srv.Get("/api/story/arcs", [this](const httplib::Request&, httplib::Response& res) {
        if (m_storyArcListHandler) {
            json result = m_storyArcListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Story system not available"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/story/arc/:id — Get arc detail by ID
    srv.Get(R"(/api/story/arc/(\w+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (m_storyArcDetailHandler) {
            std::string id = req.matches[1];
            json result = m_storyArcDetailHandler(id);
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Story system not available"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/story/world — World state (factions, locations, variables)
    srv.Get("/api/story/world", [this](const httplib::Request&, httplib::Response& res) {
        if (m_storyWorldHandler) {
            json result = m_storyWorldHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            json err = {{"error", "Story system not available"}};
            res.status = 503;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/load — Load world definition from JSON
    srv.Post("/api/story/load", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_load_world", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/character/add — Add a character
    srv.Post("/api/story/character/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_add_character", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/character/remove — Remove a character
    srv.Post("/api/story/character/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_remove_character", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/event — Trigger a world event
    srv.Post("/api/story/event", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_trigger_event", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/arc/add — Add a story arc
    srv.Post("/api/story/arc/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_add_arc", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/variable — Set a world variable
    srv.Post("/api/story/variable", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_set_variable", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/agency — Set character agency level
    srv.Post("/api/story/agency", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_set_agency", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/story/knowledge — Add starting knowledge to a character
    srv.Post("/api/story/knowledge", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("story_add_knowledge", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // GAME DEFINITION (AI Game Development)
    // ====================================================================

    // POST /api/game/load_definition — Load a complete game from a single JSON definition
    // Returns immediately with async_id; poll GET /api/async/:id for result
    srv.Post("/api/game/load_definition", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            std::string asyncId = queueAsync("load_game_definition", params);
            json response = {{"status", "accepted"}, {"async_id", asyncId}, {"action", "load_game_definition"}};
            res.set_content(response.dump(), "application/json");
        } catch (const json::exception& e) {
            // Log the parse failure (with a body preview) so a bad payload — e.g.
            // a non-ASCII bullet char in a string — is diagnosable server-side
            // instead of just surfacing as an opaque client error.
            LOG_WARN("EngineAPIServer", "load_definition: invalid JSON ({}), {} bytes, preview: '{}'",
                     e.what(), req.body.size(), req.body.substr(0, 200));
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/game/export_definition — Export current game state as a game definition
    srv.Get("/api/game/export_definition", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("export_game_definition", json{}, 10000);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/game/validate_definition — Validate a game definition without loading
    srv.Post("/api/game/validate_definition", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("validate_game_definition", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/game/create_npc — Composite: spawn NPC + dialogue + story character in one call
    srv.Post("/api/game/create_npc", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("create_game_npc", params, 30000);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // ====================================================================
    // PROJECT BUILD (engine-as-editor workflow)
    // ====================================================================

    // GET /api/project/info — Project metadata (dir, game.json, etc.)
    srv.Get("/api/project/info", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("project_info", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/project/build — Build the game project via cmake
    // Uses JobSystem if available so the game loop stays responsive.
    // The HTTP thread blocks until the build finishes (up to 5 min).
    srv.Post("/api/project/build", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (!req.body.empty()) {
            try { params = json::parse(req.body); }
            catch (...) {} // use defaults if body not valid JSON
        }

        if (m_jobSystem) {
            // Submit build as a background job via the main thread
            json submitResult = queueAndWait("job_submit",
                json{{"type", "project_build"}, {"params", params}}, 5000);

            if (!submitResult.value("success", false)) {
                res.set_content(submitResult.dump(), "application/json");
                return;
            }

            uint64_t jobId = submitResult["job_id"].get<uint64_t>();

            // Poll on the HTTP thread until complete (doesn't block game loop)
            for (;;) {
                auto status = m_jobSystem->getJobStatus(jobId);
                if (!status) {
                    res.set_content(json{{"success", false},
                        {"error", "Build job lost"}}.dump(), "application/json");
                    return;
                }
                if (status->state == JobState::Complete ||
                    status->state == JobState::Failed ||
                    status->state == JobState::Cancelled) {
                    res.set_content(status->result.dump(), "application/json");
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
        } else {
            // Fallback: synchronous build on game loop thread
            json result = queueAndWait("project_build", params, 300000);
            res.set_content(result.dump(), "application/json");
        }
    });

    // POST /api/project/run — Launch the built game executable
    srv.Post("/api/project/run", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (!req.body.empty()) {
            try { params = json::parse(req.body); }
            catch (...) {}
        }
        json result = queueAndWait("project_run", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/projects/list — List all discovered + recent projects
    srv.Get("/api/projects/list", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("projects_list", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/projects/create — Scaffold a new empty project
    srv.Post("/api/projects/create", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (!req.body.empty()) {
            try { params = json::parse(req.body); }
            catch (...) {}
        }
        json result = queueAndWait("projects_create", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/projects/open — Open/switch to a project
    srv.Post("/api/projects/open", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (!req.body.empty()) {
            try { params = json::parse(req.body); }
            catch (...) {}
        }
        // A launcher-cold open may populate the global template library before
        // loading the definition. Keep the HTTP/MCP path attached to that real
        // operation instead of returning the default five-second timeout while
        // the main thread continues switching projects behind the caller.
        json result = queueAndWait("projects_open", params, 120000);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // INVENTORY ENDPOINTS
    // ====================================================================

    // GET /api/inventory — Get inventory state (all slots, hotbar, selected)
    srv.Get("/api/inventory", [this](const httplib::Request&, httplib::Response& res) {
        if (m_inventoryHandler) {
            json result = m_inventoryHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Inventory handler not configured"}}.dump(), "application/json");
        }
    });

    // POST /api/inventory/give — Give items to player
    srv.Post("/api/inventory/give", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("inventory_give", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/inventory/take — Remove items from player
    srv.Post("/api/inventory/take", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("inventory_take", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/inventory/select — Set selected hotbar slot
    // POST /api/inventory/use {item?} - use an item (drink a potion) exactly as the UseItem key does; empty item =
    // the selected slot. Refusals come back with the reason (core/ItemUse.h).
    srv.Post("/api/inventory/screen", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            res.set_content(queueAndWait("inventory_screen", params).dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/equipment/screen - open / act on / close the equipment screen (core/EquipmentScreen.h).
    // Physics ragdolls: {"entity": "player"|<npc>, "action": "ragdoll"|"ragdoll_recover"|"set_ragdoll"|"status",
    // impulse?, point?, enabled?...} -> the ragdoll state after the action.
    srv.Post("/api/entity/ragdoll", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            res.set_content(queueAndWait("ragdoll", params).dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    srv.Post("/api/equipment/screen", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            res.set_content(queueAndWait("equipment_screen", params).dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    srv.Post("/api/inventory/use", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            res.set_content(queueAndWait("inventory_use", params).dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    srv.Post("/api/inventory/select", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("inventory_select", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/inventory/offhand {item} - put an inventory item in the player's off hand ("" empties it);
    // GET reads what each hand draws (docs/HandAttachments.md H2). Refusals come back with the reason.
    srv.Post("/api/inventory/offhand", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("inventory_offhand", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });
    srv.Get("/api/inventory/offhand", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("inventory_offhand", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/inventory/socket {slot, socket, upgrade} — socket (or, with upgrade "", unsocket) a weapon upgrade
    // in the weapon in that slot (docs/WeaponProperties.md W5). Refused with the reason when it does not fit.
    srv.Post("/api/inventory/socket", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("inventory_socket", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/items/spawn — Spawn a holdable item as a world prop
    srv.Post("/api/items/spawn", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_item", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/items/drop — Drop one of the selected hotbar item in front of the player
    srv.Post("/api/items/drop", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            json result = queueAndWait("drop_item", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/interact — Simulate the player's [E] interact key
    srv.Post("/api/interact", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        json result = queueAndWait("interact", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/player/attack — Simulate the player's attack input (left click).
    // Body: {"type": "light"|"heavy"} (default light).
    srv.Post("/api/player/attack", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        json result = queueAndWait("player_attack", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/player/block — Hold/release the guard stance. Body: {"held": bool}.
    srv.Post("/api/player/block", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        json result = queueAndWait("player_block", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/player/dodge — Simulate a dodge/roll input.
    // Body: {"direction": "forward"|"back"|"left"|"right"} relative to facing
    // (default "back" = backstep).
    srv.Post("/api/player/dodge", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        json result = queueAndWait("player_dodge", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/player/knockout — Knock the player unconscious. Body: {"seconds": N}.
    srv.Post("/api/player/knockout", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        json result = queueAndWait("player_knockout", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/inventory/set_slot — Set a specific slot's contents
    srv.Post("/api/inventory/set_slot", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("inventory_set_slot", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/inventory/clear — Clear entire inventory
    srv.Post("/api/inventory/clear", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("inventory_clear", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/inventory/creative — Set creative mode on/off
    srv.Post("/api/inventory/creative", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("inventory_creative", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // ====================================================================
    // DAY/NIGHT CYCLE ENDPOINTS
    // ====================================================================

    // GET /api/weather — the world's weather (docs/Weather.md); POST sets it (WeatherSettings).
    srv.Get("/api/weather", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("weather_get", json::object()).dump(), "application/json");
    });
    srv.Post("/api/weather", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = req.body.empty() ? json::object() : json::parse(req.body);
            res.set_content(queueAndWait("weather_set", params).dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // GET /api/daynight — Get current day/night cycle state
    srv.Get("/api/daynight", [this](const httplib::Request&, httplib::Response& res) {
        if (m_dayNightHandler) {
            json result = m_dayNightHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Day/night handler not configured"}}.dump(), "application/json");
        }
    });

    // POST /api/daynight/set — Set day/night cycle properties
    srv.Post("/api/daynight/set", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("daynight_set", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // ====================================================================
    // ITEM REGISTRY ENDPOINTS
    // ====================================================================

    // GET /api/items — List all registered item definitions
    srv.Get("/api/items", [this](const httplib::Request&, httplib::Response& res) {
        if (m_itemListHandler) {
            json result = m_itemListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Item registry handler not configured"}}.dump(), "application/json");
        }
    });

    // GET /api/items/:id — Get a single item definition
    // Roll an item's weapon against a described target, N times: the resolver every combat path uses, without a fight
    // (docs/WeaponProperties.md). Body: {"context": {targetAC, targetTags, resistances: {resistant: [...]}, ...},
    // "count": N (1..10000), "seed": S (0 = random)}. Returns the first strikes in full plus hit/crit/damage stats.
    srv.Post(R"(/api/items/([^/]+)/strike)", [](const httplib::Request& req, httplib::Response& res) {
        auto reply = [&](int status, const json& j) { res.status = status; res.set_content(j.dump(), "application/json"); };
        const std::string itemId = req.matches[1];
        const ItemDefinition* def = ItemRegistry::instance().getItem(itemId);
        if (!def) return reply(404, {{"error", "no item '" + itemId + "'"}});
        json body = json::object();
        if (!req.body.empty()) {
            body = json::parse(req.body, nullptr, false);
            if (body.is_discarded() || !body.is_object()) return reply(400, {{"error", "body must be a JSON object"}});
        }
        const WeaponProfile profile = WeaponProfile::forItem(*def);
        if (!profile.isWeapon()) return reply(400, {{"error", "item '" + itemId + "' has no weapon damage"},
                                                    {"weapon_profile", profile.toJson()}});
        DamageResistances resistances;
        std::vector<std::string> ignored;
        const StrikeContext ctx = WeaponStrike::contextFromJson(body.value("context", json::object()), resistances, &ignored);
        const int count = std::clamp(body.value("count", 1), 1, 10000);
        const uint64_t seed = body.value("seed", uint64_t(0));
        if (seed) DiceSystem::setSeed(seed);
        json strikes = json::array();
        int hits = 0, crits = 0;
        long long damage = 0;
        for (int i = 0; i < count; ++i) {
            const StrikeResult r = WeaponStrike::resolve(profile, ctx);
            hits += r.hit; crits += r.critical; damage += r.total;
            if (i < 5) strikes.push_back(r.toJson());
        }
        if (seed) DiceSystem::setSeed(0);
        json out = {{"item", itemId}, {"source", profile.source}, {"count", count}, {"strikes", strikes},
                    {"hit_rate", double(hits) / count}, {"crit_rate", double(crits) / count},
                    {"mean_damage", double(damage) / count}};
        if (!ignored.empty()) out["ignored_context_keys"] = ignored;
        if (!profile.unsupported.empty()) out["unsupported"] = profile.unsupported;
        reply(200, out);
    });

    srv.Get(R"(/api/items/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (m_itemDetailHandler) {
            std::string itemId = req.matches[1];
            json result = m_itemDetailHandler(itemId);
            if (result.contains("error")) {
                res.status = 404;
            }
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Item registry handler not configured"}}.dump(), "application/json");
        }
    });

    // ====================================================================
    // EQUIPMENT ENDPOINTS
    // ====================================================================

    // GET /api/entity/:id/equipment — Get entity's equipped items
    srv.Get(R"(/api/entity/([^/]+)/equipment)", [this](const httplib::Request& req, httplib::Response& res) {
        if (m_equipmentGetHandler) {
            std::string entityId = req.matches[1];
            json result = m_equipmentGetHandler(entityId);
            if (result.contains("error")) {
                res.status = 404;
            }
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Equipment handler not configured"}}.dump(), "application/json");
        }
    });

    // POST /api/entity/:id/equip — Equip item (via command queue)
    srv.Post(R"(/api/entity/([^/]+)/equip)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string entityId = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.contains("itemId")) {
            res.status = 400;
            res.set_content(json{{"error", "Missing 'itemId' in body"}}.dump(), "application/json");
            return;
        }
        json params = {{"entityId", entityId}, {"itemId", body["itemId"]}};
        if (body.contains("instance_uuid")) params["instance_uuid"] = body["instance_uuid"];  // carry item-instance identity
        if (body.contains("hand")) params["hand"] = body["hand"];   // H2: "off" = the off hand
        json result = queueAndWait("equip_item", params);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/entity/:id/unequip — Unequip slot (via command queue)
    srv.Post(R"(/api/entity/([^/]+)/unequip)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string entityId = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.contains("slot")) {
            res.status = 400;
            res.set_content(json{{"error", "Missing 'slot' in body"}}.dump(), "application/json");
            return;
        }
        json params = {{"entityId", entityId}, {"slot", body["slot"]}};
        json result = queueAndWait("unequip_item", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // RPG SYSTEM ENDPOINTS  /api/rpg/...
    // ====================================================================

    // All RPG sub-paths are routed to the single m_rpgHandler.
    // GET  /api/rpg/<action>          — read-only queries
    // POST /api/rpg/<action>          — mutations (body = JSON params)

    srv.Get(R"(/api/rpg/(.+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_rpgHandler) {
            res.status = 503;
            res.set_content(json{{"error", "RPG system not initialized"}}.dump(), "application/json");
            return;
        }
        std::string action = req.matches[1];
        res.set_content(m_rpgHandler(action, json::object()).dump(), "application/json");
    });

    srv.Post(R"(/api/rpg/(.+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_rpgHandler) {
            res.status = 503;
            res.set_content(json{{"error", "RPG system not initialized"}}.dump(), "application/json");
            return;
        }
        std::string action = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) body = json::object();
        res.set_content(m_rpgHandler(action, body).dump(), "application/json");
    });

    // POST /api/matsim/<action> — MatSim lab (docs/MaterialSimPlan.md §6a): create, fill_box, step,
    // realtime, set_cell_size, resolidify, ledger, stats, view, clear, parity. Main-thread handlers
    // registered as "matsim_<action>" (Application::registerMatSimCommands).
    srv.Post(R"(/api/matsim/([a-z_]+))", [this](const httplib::Request& req, httplib::Response& res) {
        json body = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.is_object()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON object"}}.dump(), "application/json");
            return;
        }
        const std::string action = "matsim_" + std::string(req.matches[1]);
        res.set_content(queueAndWait(action, body).dump(), "application/json");
    });

    // POST /api/combat/attack — Perform an attack (via command queue)
    srv.Post("/api/combat/attack", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.contains("attackerId")) {
            res.status = 400;
            res.set_content(json{{"error", "Missing 'attackerId'"}}.dump(), "application/json");
            return;
        }
        json result = queueAndWait("combat_attack", body);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // NPC AI INSPECTION ENDPOINTS
    // ====================================================================

    // GET /api/npc/:name/blackboard — Get NPC's blackboard state
    srv.Get(R"(/api/npc/([^/]+)/blackboard)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json result = queueAndWait("get_npc_blackboard", {{"name", name}});
        if (result.contains("error")) res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/npc/:name/perception — Get NPC's perception state
    srv.Get(R"(/api/npc/([^/]+)/perception)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json result = queueAndWait("get_npc_perception", {{"name", name}});
        if (result.contains("error")) res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/:name/blackboard — Set a blackboard key
    srv.Post(R"(/api/npc/([^/]+)/blackboard)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.contains("key")) {
            res.status = 400;
            res.set_content(json{{"error", "Missing 'key' in body"}}.dump(), "application/json");
            return;
        }
        body["name"] = name;
        json result = queueAndWait("set_npc_blackboard", body);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // LOCATION & SCHEDULE ENDPOINTS
    // ====================================================================

    // GET /api/locations — List all registered locations
    srv.Get("/api/locations", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_locations", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/locations — Add a location
    srv.Post("/api/locations", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("add_location", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // POST /api/locations/remove — Remove a location
    srv.Post("/api/locations/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_location", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // DELETE /api/locations — Remove a location (alternative)
    srv.Delete("/api/locations", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_location", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            json err = {{"error", "Invalid JSON"}, {"detail", e.what()}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
        }
    });

    // GET /api/npc/:name/schedule — Get NPC's schedule
    srv.Get(R"(/api/npc/([^/]+)/schedule)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json result = queueAndWait("get_npc_schedule", {{"name", name}});
        if (result.contains("error")) res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/:name/schedule — Set NPC's schedule
    srv.Post(R"(/api/npc/([^/]+)/schedule)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}}.dump(), "application/json");
            return;
        }
        body["name"] = name;
        json result = queueAndWait("set_npc_schedule", body);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // SOCIAL SIMULATION ENDPOINTS
    // ====================================================================

    // GET /api/npc/:name/needs — Get NPC's needs
    srv.Get(R"(/api/npc/([^/]+)/needs)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json result = queueAndWait("get_npc_needs", {{"name", name}});
        if (result.contains("error")) res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/:name/needs — Set NPC's needs
    srv.Post(R"(/api/npc/([^/]+)/needs)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}}.dump(), "application/json");
            return;
        }
        body["name"] = name;
        json result = queueAndWait("set_npc_needs", body);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/npc/:name/relationships — Get NPC's relationships
    srv.Get(R"(/api/npc/([^/]+)/relationships)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json result = queueAndWait("get_npc_relationships", {{"name", name}});
        if (result.contains("error")) res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/relationships — Get all relationships
    srv.Get("/api/relationships", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_npc_relationships", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/relationship — Set a relationship
    srv.Post("/api/npc/relationship", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_npc_relationship", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/npc/interaction — Apply a social interaction
    srv.Post("/api/npc/interaction", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("apply_npc_interaction", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // GET /api/npc/:name/worldview — Get NPC's worldview
    srv.Get(R"(/api/npc/([^/]+)/worldview)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json result = queueAndWait("get_npc_worldview", {{"name", name}});
        if (result.contains("error")) res.status = 404;
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/:name/belief — Set a belief
    srv.Post(R"(/api/npc/([^/]+)/belief)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}}.dump(), "application/json");
            return;
        }
        body["name"] = name;
        json result = queueAndWait("set_npc_belief", body);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/npc/:name/opinion — Set an opinion
    srv.Post(R"(/api/npc/([^/]+)/opinion)", [this](const httplib::Request& req, httplib::Response& res) {
        std::string name = req.matches[1];
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}}.dump(), "application/json");
            return;
        }
        body["name"] = name;
        json result = queueAndWait("set_npc_opinion", body);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GAME STATE ENDPOINTS
    // ====================================================================

    // GET /api/game/pause — Get pause state
    srv.Get("/api/game/pause", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_pause_state", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/game/pause — Set pause state
    srv.Post("/api/game/pause", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) { res.status = 400; res.set_content(R"({"error":"Invalid JSON"})", "application/json"); return; }
        json result = queueAndWait("set_pause_state", body);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/game/health — Get player health state
    srv.Get("/api/game/health", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_player_health", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/game/health — Modify player health (damage/heal/kill/revive)
    srv.Post("/api/game/health", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) { res.status = 400; res.set_content(R"({"error":"Invalid JSON"})", "application/json"); return; }
        json result = queueAndWait("modify_player_health", body);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/game/respawn — Get respawn system state
    srv.Get("/api/game/respawn", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_respawn_state", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/game/respawn — Force respawn or set spawn point
    srv.Post("/api/game/respawn", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) { res.status = 400; res.set_content(R"({"error":"Invalid JSON"})", "application/json"); return; }
        json result = queueAndWait("modify_respawn", body);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/game/music — Get music playlist state
    srv.Get("/api/game/music", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_music_state", json::object());
        res.set_content(result.dump(), "application/json");
    });
    // POST /api/game/music — Control music playlist
    srv.Post("/api/game/music", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) { res.status = 400; res.set_content(R"({"error":"Invalid JSON"})", "application/json"); return; }
        json result = queueAndWait("control_music", body);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/game/save — Save player state to world database
    srv.Post("/api/game/save", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) body = json::object();
        json result = queueAndWait("save_player_state", body);
        res.set_content(result.dump(), "application/json");
    });
    // POST /api/game/load — Load player state from world database
    srv.Post("/api/game/load", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) body = json::object();
        json result = queueAndWait("load_player_state", body);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/game/save_slots — {"action": "list"} or {"action": "delete", "slot": "<name>"} (core/SaveSlots.h)
    srv.Post("/api/game/save_slots", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) body = json::object();
        json result = queueAndWait("save_slots", body);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/game/objectives — List all objectives
    srv.Get("/api/game/objectives", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_objectives", json::object());
        res.set_content(result.dump(), "application/json");
    });
    // POST /api/game/objectives — Add/complete/fail/remove objectives
    srv.Post("/api/game/objectives", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) { res.status = 400; res.set_content(R"({"error":"Invalid JSON"})", "application/json"); return; }
        json result = queueAndWait("manage_objectives", body);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // AI / LLM ENDPOINTS
    // ====================================================================

    // GET /api/ai/status — AI configuration and token usage
    srv.Get("/api/ai/status", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_ai_status", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/ai/configure — Update LLM configuration
    srv.Post("/api/ai/configure", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}}.dump(), "application/json");
            return;
        }
        json result = queueAndWait("configure_ai", body);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/ai/conversation/start — Start AI conversation with NPC
    srv.Post("/api/ai/conversation/start", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}}.dump(), "application/json");
            return;
        }
        json result = queueAndWait("start_ai_conversation", body);
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/ai/conversation/send — Send message to active AI conversation
    srv.Post("/api/ai/conversation/send", [this](const httplib::Request& req, httplib::Response& res) {
        json body = json::parse(req.body, nullptr, false);
        if (body.is_discarded()) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}}.dump(), "application/json");
            return;
        }
        json result = queueAndWait("send_ai_message", body);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // LIGHTING ENDPOINTS
    // ====================================================================

    // GET /api/lights — List all lights and ambient level
    srv.Get("/api/lights", [this](const httplib::Request&, httplib::Response& res) {
        if (m_lightListHandler) {
            json result = m_lightListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Light handler not configured"}}.dump(), "application/json");
        }
    });

    // POST /api/light/point/add — Add a point light
    srv.Post("/api/light/point/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("add_point_light", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/light/spot/add — Add a spot light
    srv.Post("/api/light/spot/add", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("add_spot_light", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/light/remove — Remove a light by ID
    srv.Post("/api/light/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_light", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/light/update — Update a light's properties
    srv.Post("/api/light/update", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("update_light", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/ambient — Set ambient light strength
    srv.Post("/api/ambient", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_ambient", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // ====================================================================
    // VFX ENDPOINTS
    // ====================================================================

    // GET /api/debug/gpu_scopes — Per-pass GPU timings (timestamp scopes) for the last frame
    srv.Get("/api/debug/gpu_scopes", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_gpu_scopes", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/debug/gpu_timing?frames=N — GPU scope timing HISTORY (docs/PerfProgram2026-09.md, I1):
    // per scope median/p90/p99/mean/last over the last N accepted frames (N clamped to [1, 240],
    // omitted = all held), plus gpu_frame_ms for the whole command buffer. Unlike gpu_scopes (one
    // frame, ~2 frames stale) this is what perf numbers should be read from.
    srv.Get("/api/debug/gpu_timing", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("frames")) params["frames"] = req.get_param_value("frames");
        json result = queueAndWait("get_gpu_timing", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/debug/light_stats — light census (docs/PerfProgram2026-09.md, I3): registered /
    // uploaded / dropped, unique positions (duplicate lights each still march per fragment),
    // by_source, radius histogram, and the CPU cost of selection + the emissive reconcile. Read-only.
    srv.Get("/api/debug/light_stats", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_light_stats", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/debug/voxel_tiers?per_chunk=0|1&covered=0|1 — voxel tier census (PerfProgram I5):
    // per tier (cube/sub/micro/LOD cell) stored objects, merged instances, pre-merge unit faces,
    // instances drawn this view (main + each shadow cascade), CPU/GPU bytes. covered=1 adds cube
    // faces hidden behind opaque fine detail (costlier). Read-only.
    srv.Get("/api/debug/voxel_tiers", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("per_chunk")) params["per_chunk"] = req.get_param_value("per_chunk");
        if (req.has_param("covered")) params["covered"] = req.get_param_value("covered");
        res.set_content(queueAndWait("get_voxel_tiers", params, 30000).dump(), "application/json");
    });

    // POST /api/debug/tier_mask {main:[cube,sub,micro], shadow:[cube,sub,micro]} — per-tier draw
    // masks for GPU cost attribution (PerfProgram I6). Omitted array = unchanged; a malformed one
    // is refused and NOTHING is applied. Default all-true. While a mask is active,
    // shadow_chunks_drawn counts indirect commands, not chunks.
    srv.Post("/api/debug/tier_mask", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_tier_mask", params).dump(), "application/json");
    });

    // GET /api/debug/cpu_timing?frames=N — CPU scope HISTORY of the render path (PerfProgram I7),
    // same statistics as gpu_timing (drawFrame > dirty flush, fence wait, setup, record, submit, ...).
    srv.Get("/api/debug/cpu_timing", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("frames")) params["frames"] = req.get_param_value("frames");
        res.set_content(queueAndWait("get_cpu_timing", params).dump(), "application/json");
    });

    // GET /api/debug/hud_cost[?on=0|1] -- HUD provider cost per key over the LAST frame (ms, calls), slowest first.
    // The first call turns the timing on (read again a frame later); on=0 turns it off.
    srv.Get("/api/debug/hud_cost", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("on")) params["on"] = req.get_param_value("on") != "0";
        res.set_content(queueAndWait("get_hud_cost", params).dump(), "application/json");
    });

    // GET /api/debug/combat_route?x1&y1&z1&x2&y2&z2 -- the route the combat approach would take (the same search the
    // real-time and turn-based approach use), or none. For "no approach route" reports.
    srv.Get("/api/debug/combat_route", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        for (const char* k : {"x1", "y1", "z1", "x2", "y2", "z2"}) {
            if (!req.has_param(k)) {
                res.status = 400;
                res.set_content(json{{"error", "x1, y1, z1, x2, y2, z2 parameters required"}}.dump(), "application/json");
                return;
            }
            params[k] = std::stof(req.get_param_value(k));
        }
        res.set_content(queueAndWait("debug_combat_route", params).dump(), "application/json");
    });

    // ---- City benchmark tooling (docs/PerfProgram2026-09.md section 16) ----
    // GET /api/debug/frame_pacing?frames=N -- main-loop phases (PerformanceProfiler scopes) + Frame
    // Interval, statistics AND the raw per-frame series (I11).
    srv.Get("/api/debug/frame_pacing", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("frames")) params["frames"] = req.get_param_value("frames");
        res.set_content(queueAndWait("get_frame_pacing", params).dump(), "application/json");
    });
    // POST /api/debug/record {start:true, max_frames:N} | {stop:true}; GET /api/debug/record?from=K&count=M
    // -- the route recorder (I15). Read AFTER a route: requests during a measured route perturb it.
    srv.Post("/api/debug/record", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("record_control", params).dump(), "application/json");
    });
    srv.Get("/api/debug/record", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        if (req.has_param("from")) params["from"] = req.get_param_value("from");
        if (req.has_param("count")) params["count"] = req.get_param_value("count");
        res.set_content(queueAndWait("record_dump", params, 30000).dump(), "application/json");
    });
    // POST /api/camera/path {waypoints, speed_u_per_s, loop, stream_follow} | {stop:true}; GET = status
    // -- constant-speed camera path; the streaming focus follows it (I12/I14).
    srv.Post("/api/camera/path", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded() || !params.is_object() || params.empty())
            params = json{{"invalid", true}};   // an empty POST must not read as a GET
        res.set_content(queueAndWait("camera_path", params).dump(), "application/json");
    });
    srv.Get("/api/camera/path", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("camera_path", json::object()).dump(), "application/json");
    });

    // GET /api/debug/frame_profile — Per-phase CPU frame profile tree (input/update/render)
    srv.Get("/api/debug/frame_profile", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_frame_profile", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/debug/quad_draw — D1 6-index quad-draw toggle. Body: { "enabled": bool }
    srv.Post("/api/debug/quad_draw", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_quad_draw", params).dump(), "application/json");
    });

    // POST /api/debug/region_arenas — Phase 4.3 arena toggle + stats. Body: { "enabled": bool? }
    srv.Post("/api/debug/region_arenas", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_region_arenas", params).dump(), "application/json");
    });

    // POST /api/debug/pipeline_stats — D0/D1 pipeline-statistics gate. Body: { "enabled": bool }
    srv.Post("/api/debug/pipeline_stats", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_pipeline_stats", params).dump(), "application/json");
    });

    // POST /api/debug/distance_lod — C5 distance-driven LOD.
    // Body: { "enabled": bool, "target_pixels": float, "budget": int }
    // POST /api/debug/far_lod — C3.3: draw NON-RESIDENT chunks from the persisted pyramid.
    // Body: { "enabled": bool }  (empty body = report only). Default OFF.
    srv.Post("/api/debug/far_lod", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_far_lod", params, 30000).dump(), "application/json");
    });

    srv.Post("/api/debug/distance_lod", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_distance_lod", params, 30000).dump(), "application/json");
    });

    // POST /api/debug/damage_stages — P4 stage-count A/B. Body: { "stages": int }
    // (empty body = report only). Clamped [1,15]; forces a full re-mesh so the change is
    // actually visible, and echoes the APPLIED value + chunks re-meshed.
    srv.Post("/api/debug/damage_stages", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_damage_stages", params, 60000).dump(), "application/json");
    });

    // POST /api/debug/shadow — shadow draw distance A/B. Body: { "distance": float }
    // (empty body = report only). Reach vs texel density vs shadow-pass draw count.
    srv.Post("/api/debug/shadow", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_shadow", params, 30000).dump(), "application/json");
    });

    // POST /api/flora/{preview,state,damage,plant,growth,place_plant,stand_age,species} -- docs/TreeSystemPlan.md §4 (phase 3.5):
    // the flora API (fields and returns: the §4 table). Each queues "flora_<action>" to the main thread.
    for (const char* a : {"preview", "state", "damage", "plant", "growth", "place_plant", "stand_age", "species"}) {
        const std::string action = a;
        srv.Post(("/api/flora/" + action).c_str(), [this, action](const httplib::Request& req, httplib::Response& res) {
            json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
            if (params.is_discarded()) params = json::object();
            res.set_content(queueAndWait("flora_" + action, params, 60000).dump(), "application/json");
        });
    }

    // POST /api/debug/flora_plan — the deterministic flora plan near {x,z,radius}: the SAME
    // planFlora both near stamping and the far tree tiers consume. Tree-LOD harness support
    // (tools/tree_lod_harness.py) — lets a probe aim at a REAL generator tree.
    srv.Post("/api/debug/flora_plan", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("flora_plan", params, 30000).dump(), "application/json");
    });

    // POST /api/debug/lod_level — C4 THE CUT. Body: { "level": int }. 0 = full detail.
    srv.Post("/api/debug/lod_level", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_lod_level", params, 60000).dump(), "application/json");
    });

    // POST /api/debug/gpu_driven_shadow — C2.1 multidraw shadow submission. Body: {"enabled":bool}
    srv.Post("/api/debug/gpu_driven_shadow", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_gpu_driven_shadow", params).dump(), "application/json");
    });

    // POST /api/debug/screen_space_lod — C1 screen-space LOD toggle (docs/ContinuousLodPlan.md).
    // Body: { "enabled": bool }. Returns the live lod_view_scale (1.0 at the reference config).
    srv.Post("/api/debug/screen_space_lod", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_screen_space_lod", params).dump(), "application/json");
    });

    // GET /api/debug/lod_report — LOD observability (docs/LodTierLedger.md): live per-tier
    // thresholds (as the running frame uses them) + active-level histograms + per-structure
    // proxy state. THE instrument for measuring where LOD kicks in.
    srv.Get("/api/debug/lod_report", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("lod_report", json::object(), 30000).dump(),
                        "application/json");
    });

    // GET /api/debug/load_state — every loading pipeline's queue depth (chunk generation,
    // remesh backlog, far tiles, tree species meshes, structure proxies) + one `settled`
    // verdict: true when the world has finished loading in around the current camera.
    srv.Get("/api/debug/load_state", [this](const httplib::Request&, httplib::Response& res) {
        res.set_content(queueAndWait("load_state", json::object(), 30000).dump(),
                        "application/json");
    });

    // POST /api/debug/lod_probe — Body: { "x": f, "y": f, "z": f }. For that world position:
    // each tier's selected level at the current camera + bracketing thresholds.
    srv.Post("/api/debug/lod_probe", [this](const httplib::Request& req, httplib::Response& res) {
        json params = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("lod_probe", params, 30000).dump(), "application/json");
    });

    // POST /api/debug/shadow_cull — D1c shadow light-frustum cull toggle. Body: { "enabled": bool }
    srv.Post("/api/debug/shadow_cull", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::parse(req.body, nullptr, false);
        if (params.is_discarded()) params = json::object();
        res.set_content(queueAndWait("set_shadow_cull", params).dump(), "application/json");
    });

    // POST /api/vfx/spawn — Spawn a lightweight particle VFX burst at a position
    srv.Post("/api/vfx/spawn", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("spawn_vfx", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/vfx/projectile — Cast a travelling projectile VFX from -> to
    srv.Post("/api/vfx/projectile", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("cast_vfx_projectile", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/vfx/beam — Fire a sustained beam VFX from -> to
    srv.Post("/api/vfx/beam", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("cast_vfx_beam", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/damage/apply — Apply area destruction damage at a point
    // POST /api/physics/impulse - push EXISTING debris and CPU bodies (DebrisInteractionPlan
    // Phase 4). Body: x,y,z (m), radius (m), impulse (N*s at the centre), up_bias (0..1),
    // optional direction {x,y,z} + half_angle_deg for a cone, worlds "gpu"|"cpu"|"both".
    srv.Post("/api/physics/impulse", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("physics_impulse", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    srv.Post("/api/damage/apply", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("apply_damage", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/spell/cast — Cast a real spell's VFX via the Layer-3 mapper (gameplay modifiers)
    srv.Post("/api/spell/cast", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("cast_spell", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/vfx/test_spell — Cast a composed test spell via the VfxDirector
    srv.Post("/api/vfx/test_spell", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("cast_test_spell", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/vfx/field — Raise a sustained field/shell VFX at a center
    srv.Post("/api/vfx/field", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("cast_vfx_field", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/vfx/dismiss — End a sustained VFX (field/beam) by instance id
    srv.Post("/api/vfx/dismiss", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("dismiss_vfx", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // ====================================================================
    // AUDIO ENDPOINTS
    // ====================================================================

    // GET /api/audio/sounds — List available sound files
    srv.Get("/api/audio/sounds", [this](const httplib::Request&, httplib::Response& res) {
        if (m_soundListHandler) {
            json result = m_soundListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Sound handler not configured"}}.dump(), "application/json");
        }
    });

    // GET /api/audio/state — Listener pose + active/pooled sound counts, read
    // back from the live AudioSystem. The probe that makes "the listener
    // follows the camera" falsifiable at runtime (editor AND standalone).
    srv.Get("/api/audio/state", [this](const httplib::Request&, httplib::Response& res) {
        json result = queueAndWait("get_audio_state", json::object());
        res.set_content(result.dump(), "application/json");
    });

    // POST /api/audio/play — Play a sound (2D or 3D)
    srv.Post("/api/audio/play", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("play_sound", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/audio/volume — Set channel volume
    srv.Post("/api/audio/volume", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("set_volume", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // ====================================================================
    // JOB SYSTEM ENDPOINTS — Async background job management
    // ====================================================================

    // POST /api/job/submit — Submit a new background job
    // Body: {"type": "fill_region", "params": {...}}
    // Returns: {"job_id": 123, "status": "Pending"}
    srv.Post("/api/job/submit", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_jobSystem) {
            res.status = 503;
            res.set_content(json{{"error", "Job system not available"}}.dump(), "application/json");
            return;
        }

        json params;
        try {
            params = json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON body"}}.dump(), "application/json");
            return;
        }

        if (!params.contains("type")) {
            res.status = 400;
            res.set_content(json{{"error", "Missing 'type' field"}}.dump(), "application/json");
            return;
        }

        std::string jobType = params["type"].get<std::string>();
        json jobParams = params.value("params", json::object());

        // Queue a command on the main thread to submit the job
        // (The main thread has access to ChunkManager and other state
        //  needed to construct the job's work function)
        json result = queueAndWait("job_submit", json{{"type", jobType}, {"params", jobParams}}, 5000);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/job/:id — Get job status/progress
    // Returns: {"job_id": 123, "state": "Running", "progress": 0.45, "message": "Filling voxels..."}
    srv.Get(R"(/api/job/(\d+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_jobSystem) {
            res.status = 503;
            res.set_content(json{{"error", "Job system not available"}}.dump(), "application/json");
            return;
        }

        uint64_t jobId = std::stoull(req.matches[1].str());
        auto status = m_jobSystem->getJobStatus(jobId);
        if (!status) {
            // [no-frozen-engine] main-thread sliced jobs share the same lookup surface
            if (m_mainThreadJobs) {
                json mt = m_mainThreadJobs->statusJson(jobId);
                if (!mt.is_null()) {
                    res.set_content(mt.dump(), "application/json");
                    return;
                }
            }
            res.status = 404;
            res.set_content(json{{"error", "Job not found"}, {"job_id", jobId}}.dump(), "application/json");
            return;
        }

        res.set_content(status->toJson().dump(), "application/json");
    });

    // GET /api/jobs — List all active jobs
    // Returns: {"jobs": [{...}, {...}]}
    srv.Get("/api/jobs", [this](const httplib::Request&, httplib::Response& res) {
        if (!m_jobSystem) {
            res.status = 503;
            res.set_content(json{{"error", "Job system not available"}}.dump(), "application/json");
            return;
        }

        auto jobs = m_jobSystem->listJobs();
        json jobArray = json::array();
        for (auto& s : jobs) {
            jobArray.push_back(s.toJson());
        }
        if (m_mainThreadJobs)                     // merged: ONE progress surface for callers
            for (auto& mj : m_mainThreadJobs->listJson()) jobArray.push_back(mj);
        res.set_content(json{{"jobs", jobArray}, {"count", jobArray.size()}}.dump(), "application/json");
    });

    // POST /api/job/:id/cancel — Cancel a running or pending job
    // Returns: {"job_id": 123, "cancelled": true}
    srv.Post(R"(/api/job/(\d+)/cancel)", [this](const httplib::Request& req, httplib::Response& res) {
        if (!m_jobSystem) {
            res.status = 503;
            res.set_content(json{{"error", "Job system not available"}}.dump(), "application/json");
            return;
        }

        uint64_t jobId = std::stoull(req.matches[1].str());
        bool cancelled = m_jobSystem->cancelJob(jobId);
        if (!cancelled && m_mainThreadJobs) cancelled = m_mainThreadJobs->cancel(jobId);
        res.set_content(json{{"job_id", jobId}, {"cancelled", cancelled}}.dump(), "application/json");
    });

    // ====================================================================
    // Custom UI Menu Management
    // ====================================================================

    // GET /api/ui/menus — List all registered UI screens and visibility
    srv.Get("/api/ui/menus", [this](const httplib::Request&, httplib::Response& res) {
        if (m_menuListHandler) {
            json result = m_menuListHandler();
            res.set_content(result.dump(), "application/json");
        } else {
            res.status = 503;
            res.set_content(json{{"error", "Menu list handler not configured"}}.dump(), "application/json");
        }
    });

    // POST /api/ui/menu — Create a menu from JSON definition
    // Body: { "name": "settings", "definition": { ... MenuDefinition JSON ... } }
    srv.Post("/api/ui/menu", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("create_menu", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/ui/menu/show — Show a menu screen
    // Body: { "name": "settings" }
    srv.Post("/api/ui/menu/show", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("show_menu", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/ui/menu/hide — Hide a menu screen
    // Body: { "name": "settings" }
    srv.Post("/api/ui/menu/hide", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("hide_menu", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/ui/menu/toggle — Toggle a menu screen's visibility
    // Body: { "name": "settings" }
    srv.Post("/api/ui/menu/toggle", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("toggle_menu", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // POST /api/ui/menu/remove — Remove a menu screen
    // Body: { "name": "settings" }
    srv.Post("/api/ui/menu/remove", [this](const httplib::Request& req, httplib::Response& res) {
        try {
            json params = json::parse(req.body);
            json result = queueAndWait("remove_menu", params);
            res.set_content(result.dump(), "application/json");
        } catch (const json::exception& e) {
            res.status = 400;
            res.set_content(json{{"error", "Invalid JSON"}, {"detail", e.what()}}.dump(), "application/json");
        }
    });

    // ====================================================================
    // ASYNC RESULT POLLING
    // ====================================================================

    // ====================================================================
    // GET /api/navgrid/cell?x=&z= — Query NavGrid cell walkability
    // ====================================================================
    srv.Get("/api/navgrid/cell", [this](const httplib::Request& req, httplib::Response& res) {
        if (!req.has_param("x") || !req.has_param("z")) {
            res.status = 400;
            res.set_content(json{{"error", "x and z parameters required"}}.dump(), "application/json");
            return;
        }
        json params = {{"x", std::stoi(req.get_param_value("x"))},
                       {"z", std::stoi(req.get_param_value("z"))}};
        json result = queueAndWait("navgrid_cell", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/navgraph/path?x1=&z1=&x2=&z2=[&y1=&y2=] — 3D NavGraph route
    // (what schedule-driven NPC movers actually use; navgrid = 2.5D proxy)
    // ====================================================================
    srv.Get("/api/navgraph/path", [this](const httplib::Request& req, httplib::Response& res) {
        if (!req.has_param("x1") || !req.has_param("z1") ||
            !req.has_param("x2") || !req.has_param("z2")) {
            res.status = 400;
            res.set_content(json{{"error", "x1, z1, x2, z2 parameters required"}}.dump(), "application/json");
            return;
        }
        json params = {{"x1", std::stof(req.get_param_value("x1"))},
                       {"z1", std::stof(req.get_param_value("z1"))},
                       {"x2", std::stof(req.get_param_value("x2"))},
                       {"z2", std::stof(req.get_param_value("z2"))}};
        if (req.has_param("y1")) params["y1"] = std::stof(req.get_param_value("y1"));
        if (req.has_param("y2")) params["y2"] = std::stof(req.get_param_value("y2"));
        json result = queueAndWait("navgraph_path", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/navgraph/column?x=&z=[&y0=&y1=] — dump one NavGraph column
    // (surfaces, micro feet heights, edges + lateral slack, obstacle cells)
    // ====================================================================
    // GET /api/walk/probe?x=&y=&z=[&radius=] - the walkability gate's TraversalProbe flood
    // from a micro feet position (diagnostic; see WalkabilityGateAndPlaytestLoop.md).
    srv.Get("/api/walk/probe", [this](const httplib::Request& req, httplib::Response& res) {
        json params = json::object();
        for (const char* k : {"x", "y", "z", "radius"})
            if (req.has_param(k)) params[k] = std::stoi(req.get_param_value(k));
        json result = queueAndWait("traversal_probe", params, 30000);
        res.set_content(result.dump(), "application/json");
    });

    srv.Get("/api/navgraph/column", [this](const httplib::Request& req, httplib::Response& res) {
        if (!req.has_param("x") || !req.has_param("z")) {
            res.status = 400;
            res.set_content(json{{"error", "x, z parameters required"}}.dump(), "application/json");
            return;
        }
        json params = {{"x", std::stoi(req.get_param_value("x"))},
                       {"z", std::stoi(req.get_param_value("z"))}};
        if (req.has_param("y0")) params["y0"] = std::stoi(req.get_param_value("y0"));
        if (req.has_param("y1")) params["y1"] = std::stoi(req.get_param_value("y1"));
        json result = queueAndWait("navgraph_column", params);
        res.set_content(result.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/navgrid/path?x1=&z1=&x2=&z2= — Compute A* path
    // ====================================================================
    srv.Get("/api/navgrid/path", [this](const httplib::Request& req, httplib::Response& res) {
        if (!req.has_param("x1") || !req.has_param("z1") ||
            !req.has_param("x2") || !req.has_param("z2")) {
            res.status = 400;
            res.set_content(json{{"error", "x1, z1, x2, z2 parameters required"}}.dump(), "application/json");
            return;
        }
        json params = {{"x1", std::stoi(req.get_param_value("x1"))},
                       {"z1", std::stoi(req.get_param_value("z1"))},
                       {"x2", std::stoi(req.get_param_value("x2"))},
                       {"z2", std::stoi(req.get_param_value("z2"))}};
        json result = queueAndWait("navgrid_path", params);
        res.set_content(result.dump(), "application/json");
    });

    // GET /api/async/:id — Poll for async command result
    srv.Get(R"(/api/async/(\d+))", [this](const httplib::Request& req, httplib::Response& res) {
        std::string asyncId = req.matches[1].str();
        std::lock_guard<std::mutex> lock(m_asyncMutex);
        auto it = m_asyncResults.find(asyncId);
        if (it == m_asyncResults.end()) {
            res.status = 404;
            res.set_content(json{{"error", "Async result not found"}, {"async_id", asyncId}}.dump(), "application/json");
        } else if (!it->second.complete) {
            res.set_content(json{{"status", "processing"}, {"async_id", asyncId}}.dump(), "application/json");
        } else {
            json result = it->second.result;
            result["status"] = "complete";
            result["async_id"] = asyncId;
            m_asyncResults.erase(it);
            res.set_content(result.dump(), "application/json");
        }
    });
}

// ============================================================================
// Queue-and-Wait Helper
// ============================================================================

json EngineAPIServer::queueAndWait(const std::string& action, const json& params, int timeoutMs) {
    auto promise = std::make_shared<std::promise<json>>();
    auto future = promise->get_future();
    auto requestState = std::make_shared<APIRequestState>();

    APICommand cmd;
    cmd.action = action;
    cmd.params = params;
    cmd.requestId = m_nextRequestId.fetch_add(1);
    cmd.requestState = requestState;
    cmd.onComplete = [promise, requestState](json response) {
        requestState->markCompleted();
        promise->set_value(std::move(response));
    };

    m_commandQueue->push(std::move(cmd));

    // Wait for the game loop to process the command
    auto status = future.wait_for(std::chrono::milliseconds(timeoutMs));
    if (status == std::future_status::timeout) {
        // Expiry and game-loop dispatch race through one atomic transition.
        // If expiry wins, the command is guaranteed not to execute later. If
        // dispatch already won, wait for its real result instead of reporting a
        // timeout for an operation that is already mutating engine state.
        if (requestState->expireIfPending()) {
            return json{{"error", "Request expired waiting for game loop"},
                        {"expired", true},
                        {"action", action},
                        {"timeout_ms", timeoutMs}};
        }
    }

    return future.get();
}

// ============================================================================
// Queue-Async Helper (non-blocking)
// ============================================================================

std::string EngineAPIServer::queueAsync(const std::string& action, const json& params) {
    std::string asyncId = std::to_string(m_nextAsyncId.fetch_add(1));

    {
        std::lock_guard<std::mutex> lock(m_asyncMutex);
        m_asyncResults[asyncId] = AsyncResult{false, {}};
    }

    APICommand cmd;
    cmd.action = action;
    cmd.params = params;
    cmd.requestId = m_nextRequestId.fetch_add(1);
    cmd.onComplete = [this, asyncId](json response) {
        std::lock_guard<std::mutex> lock(m_asyncMutex);
        auto it = m_asyncResults.find(asyncId);
        if (it != m_asyncResults.end()) {
            it->second.complete = true;
            it->second.result = std::move(response);
        }
    };

    m_commandQueue->push(std::move(cmd));
    return asyncId;
}

} // namespace Core
} // namespace Phyxel
