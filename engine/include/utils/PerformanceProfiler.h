#pragma once

#include "core/Types.h"
#include <chrono>
#include <vector>
#include <unordered_map>
#include <string>
#include <memory>

namespace Phyxel {

class CpuTimingRecorder;

class PerformanceProfiler {
public:
    // Frame pacing (docs/PerfProgram2026-09.md section 16, I11): when set, every frame and every
    // ScopedTimer/PROFILE_SCOPE scope is ALSO recorded into `recorder` (the same history and statistics
    // as the GPU/CPU render scopes), so GET /api/debug/frame_pacing sees exactly the main-loop scopes
    // this profiler already has, instead of a parallel set that could drift. The recorder additionally
    // gets "Frame Interval", the wall time between consecutive endFrame() calls. nullptr = off.
    void setFrameRecorder(CpuTimingRecorder* recorder) { frameRecorder_ = recorder; }
    uint64_t frameRecorderSerial() const { return frameRecorderSerial_; }
    // Attach an already-measured value to the frame currently being recorded. This is for
    // subsystem timers that need a stable, named split but cannot be expressed as nested scopes
    // (for example, a GPU call collected this frame whose device work was submitted earlier).
    // The value uses the same frame serial/history as the ordinary main-loop scopes.
    void recordFrameMeasurement(const char* name, double ms);

    PerformanceProfiler();
    ~PerformanceProfiler() = default;

    // Frame lifecycle
    void startFrame();
    void endFrame();

    // Timing utilities
    void startTimer(const std::string& name);
    void endTimer(const std::string& name);
    double getTimerDuration(const std::string& name) const;

    // Culling metrics
    void recordFrustumCulling(int totalObjects, int culled, double timeMs);
    void recordOcclusionCulling(int totalObjects, int culled, double timeMs);
    void recordFaceCulling(int totalFaces, int culled, double timeMs);

    // Memory bandwidth tracking
    void recordMemoryTransfer(size_t bytes, const std::string& bufferType = "generic");
    void recordBufferUpdate(const std::string& bufferType, size_t oldSize, size_t newSize);

    // GPU timing (placeholder for future Vulkan timestamp queries)
    void recordGPUTiming(const std::string& operation, double timeMs);

    // Statistics and reporting
    FrameTiming getCurrentFrameStats() const;
    DetailedFrameTiming getCurrentDetailedStats() const;
    
    void printFrameReport() const;
    void printDetailedReport() const;
    void printMemoryReport() const;
    void printCullingReport() const;

    // Performance analysis
    double getAverageFPS(int frames = 60) const;
    double getAverageFrameTime(int frames = 60) const;
    double getCullingEfficiency() const;
    
    // Reset statistics
    void resetStats();

    // Hierarchical Profiling
    struct ProfilerNode {
        std::string name;
        double durationMs = 0.0;
        std::chrono::high_resolution_clock::time_point startTime;
        std::vector<std::shared_ptr<ProfilerNode>> children;
        ProfilerNode* parent = nullptr;
        int callCount = 0;
    };

    void startScope(const std::string& name);
    void endScope();
    const ProfilerNode* getLastFrameRoot() const { return lastFrameRoot.get(); }
    
    // Debugging
    std::string dumpFrameToJSON() const;

private:
    struct Timer {
        std::chrono::high_resolution_clock::time_point startTime;
        double accumulatedTime = 0.0;
        bool isRunning = false;
    };

    // Hierarchical Profiling State
    std::shared_ptr<ProfilerNode> currentRoot;
    ProfilerNode* currentNode = nullptr;
    std::shared_ptr<ProfilerNode> lastFrameRoot;

    struct CullingStats {
        int totalObjectsProcessed = 0;
        int totalCulled = 0;
        double totalTime = 0.0;
        int frameCount = 0;

        double getEfficiency() const {
            return totalObjectsProcessed > 0 ? (double)totalCulled / totalObjectsProcessed * 100.0 : 0.0;
        }

        double getAverageTime() const {
            return frameCount > 0 ? totalTime / frameCount : 0.0;
        }
    };

    struct MemoryStats {
        size_t totalBytesTransferred = 0;
        size_t frameCount = 0;
        std::unordered_map<std::string, size_t> bufferSizes;
        std::unordered_map<std::string, size_t> transfersByType;

        double getAverageTransferPerFrame() const {
            return frameCount > 0 ? (double)totalBytesTransferred / frameCount : 0.0;
        }
    };

    // Frame timing
    std::chrono::high_resolution_clock::time_point frameStartTime;
    std::vector<double> frameTimings;
    static constexpr size_t MAX_FRAME_SAMPLES = 120; // 2 seconds at 60fps

    // Named timers
    std::unordered_map<std::string, Timer> timers;

    // Culling statistics
    CullingStats frustumCullingStats;
    CullingStats occlusionCullingStats;
    CullingStats faceCullingStats;

    // Memory tracking
    MemoryBandwidthTracker bandwidthTracker;
    MemoryStats memoryStats;

    // Current frame data
    FrameTiming currentFrameTiming;
    DetailedFrameTiming currentDetailedTiming;

    // GPU timing data (for future implementation)
    std::unordered_map<std::string, double> gpuTimings;

    // Helper methods
    void updateFrameTimings();
    void calculateMemoryBandwidth();

    CpuTimingRecorder* frameRecorder_ = nullptr;
    uint64_t frameRecorderSerial_ = 0;
    std::chrono::high_resolution_clock::time_point lastFrameEnd_{};
    bool haveLastFrameEnd_ = false;
};

// RAII timer helper class
class ScopedTimer {
public:
    ScopedTimer(PerformanceProfiler* profiler, const std::string& name)
        : profiler_(profiler) {
        if (profiler_) profiler_->startScope(name);
    }

    ScopedTimer(PerformanceProfiler& profiler, const std::string& name)
        : profiler_(&profiler) {
        if (profiler_) profiler_->startScope(name);
    }

    ~ScopedTimer() {
        if (profiler_) profiler_->endScope();
    }

private:
    PerformanceProfiler* profiler_;
};

// Convenience macro for scoped timing
#define PROFILE_SCOPE(profiler, name) ScopedTimer _timer_##__LINE__(profiler, name)

} // namespace Phyxel
