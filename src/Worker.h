#pragma once

#include "Engine.h"
#include "FilesystemWatcher.h"
#include "SpscSlot.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace onda::plugin {

struct MidiCapabilities {
  bool noteOn{};
  bool noteOff{};
};

struct WorkerStatus {
  std::uint64_t revision{};
  std::filesystem::path path;
  std::string message{"No Onda file loaded"};
  bool compiling{};
  // False while preparation is queued, compiling, or waiting for the host.
  bool schemaReady{true};
  // A load error can coexist with a retained, active engine.
  bool hasError{};
  bool active{};
  bool usingProjectImage{};
  std::uint64_t engineGeneration{};
  int blockSize{};
  int latencySamples{};
  std::vector<ParameterMapping> mappings;
  std::vector<ParameterMapping> controls;
  std::vector<BufferMapping> buffers;
  // Binding choices for a failed replacement; active metadata stays intact.
  std::optional<std::vector<BufferMapping>> pendingBuffers;
  std::vector<EventMapping> events;
  MidiCapabilities midi;

  [[nodiscard]] std::span<const BufferMapping> bufferChoices() const noexcept {
    return pendingBuffers ? std::span<const BufferMapping>{*pendingBuffers}
                          : std::span<const BufferMapping>{buffers};
  }
};

struct PersistedProjectState {
  std::filesystem::path path;
  std::vector<BufferFileBinding> bufferBindings;
  ProjectImage projectImage;
};

struct PersistedStateSnapshot {
  PersistedProjectState project;
  HostParameterValues values;
};

struct EnginePublication {
  WorkerStatus status;
  PersistedProjectState project;
  std::shared_ptr<SeedValues> seed;
  HostParameterValues values;
  // Audio publishes conditional default commits; immutable values retain the
  // exact scalar for DSP and saved-state snapshots.
  mutable ControlDefaultStamps initialControlStamps{};
};

struct ProjectExportSnapshot {
  ProjectImage projectImage;
  std::uint64_t generation{};
};

class Worker final {
public:
  enum class ExistingEnginePolicy : std::uint8_t {
    retainUntilSuccess,
    deactivateImmediately,
  };

  using BuildFunction =
      std::function<BuildResult(const std::filesystem::path &, Product, double,
                                int, std::span<const BufferFileBinding>,
                                const std::optional<ParameterValues> &)>;
  using ProjectBuildFunction =
      std::function<BuildResult(const ProjectImage &, Product, double, int,
                                const std::optional<ParameterValues> &)>;
  using ParameterSource = std::function<HostParameterValues()>;
  using HostInterfaceChanged = std::function<void()>;
  using RetirementObserver = void (*)(PreparedEngine *) noexcept;

  Worker(Product product, SpscSlot<PreparedEngine *> &replacements,
         SpscSlot<PreparedEngine *> &retirements,
         std::atomic<bool> &deactivateRequested,
         BuildFunction buildFunction = {},
         RetirementObserver retirementObserver = nullptr,
         ParameterSource parameterSource = {},
         ProjectBuildFunction projectBuildFunction = {},
         HostInterfaceChanged hostInterfaceChanged = {});
  ~Worker();

  Worker(const Worker &) = delete;
  Worker &operator=(const Worker &) = delete;

  void configure(double sampleRate, int blockSize, bool fastMath = false);
  // Host lifecycle/offline callers only; never wait on a realtime thread.
  [[nodiscard]] std::uint64_t waitForPreparation();
  void
  load(std::filesystem::path path, bool seedDefaults,
       ExistingEnginePolicy policy = ExistingEnginePolicy::retainUntilSuccess);
  void loadWithBufferBindings(
      std::filesystem::path path, std::vector<BufferFileBinding> bufferBindings,
      bool seedDefaults,
      ExistingEnginePolicy policy = ExistingEnginePolicy::retainUntilSuccess);
  void restore(
      std::filesystem::path path, ProjectImage projectImage,
      std::vector<BufferFileBinding> bufferBindings,
      ExistingEnginePolicy policy = ExistingEnginePolicy::deactivateImmediately,
      std::optional<HostParameterValues> values = std::nullopt);
  void unload(bool notifyHost = true);
  void requestRebuild();
  void bindBufferFile(std::string name, std::filesystem::path path);
  void clearBuffer(std::string_view name);
  void setBufferBindings(std::vector<BufferFileBinding> bindings);

  // Called by the audio thread after adoption or retirement; never takes a
  // lock.
  void setActiveGeneration(std::uint64_t generation) noexcept {
    activeGeneration_.store(generation, std::memory_order_release);
  }

  [[nodiscard]] WorkerStatus status() const;
  [[nodiscard]] std::uint64_t statusRevision() const;
  // Non-realtime caller wakes the worker after the audio thread retires an
  // engine.
  void requestRetirementCollection();
  [[nodiscard]] std::shared_ptr<SeedValues> takeSeedValues();
  [[nodiscard]] bool hasPendingSeedValues() const noexcept {
    return hasPendingSeedValues_.load(std::memory_order_acquire);
  }
  void finishSeeding(const std::shared_ptr<SeedValues> &seed);
  // Commit Reset targets and their exact defaults before notifying listeners.
  // Serializes the metadata/value transaction with engine publication.
  [[nodiscard]] std::size_t
  resetParameters(ParameterState &slots, ControlState &controls,
                  ParameterReset bank = ParameterReset::all);
  [[nodiscard]] PersistedProjectState persistedProjectState() const;
  // Caller serializes this with parameter seeding and host state restoration.
  [[nodiscard]] PersistedStateSnapshot persistedStateSnapshot() const;
  [[nodiscard]] HostParameterValues hostParameterValues() const;
  [[nodiscard]] std::optional<ProjectExportSnapshot>
  projectExportSnapshot() const;
  [[nodiscard]] bool relinkExport(const ProjectExportSnapshot &snapshot,
                                  std::filesystem::path path);
  [[nodiscard]] bool takeProjectStateChange();
  [[nodiscard]] bool hasPreparedEngine() const noexcept {
    return hasPreparedEngine_.load(std::memory_order_acquire);
  }
  [[nodiscard]] int latencySamples() const noexcept {
    return latencySamples_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::uint64_t requestGeneration() const noexcept {
    return requestGeneration_.load(std::memory_order_acquire);
  }

private:
  struct Request {
    std::filesystem::path path;
    double sampleRate{};
    int blockSize{};
    bool fastMath{};
    bool reuseCompilation{};
    std::vector<std::string> changedBuffers;
    std::uint64_t generation{};
    // Nonzero until this selection's defaults are acknowledged by the host.
    std::uint64_t defaultSeedRevision{};
    bool recoverCheckpoint{};
    bool notifyProjectChange{true};
    std::vector<BufferFileBinding> bufferBindings;
    ProjectImage fallbackProjectImage;
  };

  struct FileStamp {
    std::filesystem::path path;
    std::uint64_t hash{};
    std::uintmax_t size{};
    std::filesystem::file_time_type modified{};
    bool exists{};

    [[nodiscard]] bool sameContents(const FileStamp &other) const noexcept {
      return path == other.path && hash == other.hash && size == other.size &&
             exists == other.exists;
    }
    friend bool operator==(const FileStamp &, const FileStamp &) = default;
  };

  struct CachedBufferFile {
    BufferFileSnapshot snapshot;
    FileStamp stamp;
  };

  void run() noexcept;
  void build(const Request &request);
  void advanceGeneration() noexcept;
  // Caller holds mutex_; preserves the current desired buffer bindings.
  void loadLocked(std::filesystem::path path, bool seedDefaults,
                  ExistingEnginePolicy policy);
  void finishRequest(std::uint64_t generation);
  void
  publishProjectState(PersistedProjectState state, bool notifyHost,
                      std::shared_ptr<SeedValues> pendingDefaults = {},
                      std::optional<HostParameterValues> values = std::nullopt);
  // Caller holds mutex_; a complete checkpoint takes precedence over requests.
  void publishIncompleteProjectState();
  // Caller holds mutex_.
  void incrementStatusRevision() noexcept;
  // Caller holds mutex_; pending committed defaults override raw host slots.
  [[nodiscard]] HostParameterValues parameterValuesLocked() const;
  void deactivateStatus() noexcept;
  // Caller holds mutex_. The callback only schedules message-thread work.
  void setHostInterface(std::vector<ParameterMapping> mappings,
                        std::vector<ParameterMapping> controls = {},
                        int latencySamples = 0) noexcept;
  void clearPublishedInterface(bool resetLatency = true) noexcept;
  void reportFailure(const char *message) noexcept;
  void collectRetired() noexcept;
  void destroy(PreparedEngine *engine) noexcept;
  // Caller holds mutex_. Engine ownership keeps the snapshot alive even while
  // adoption races a newer publication; expired entries are pruned on publish.
  [[nodiscard]] std::shared_ptr<const EnginePublication>
  activePublication() const;
  // Caller holds mutex_; restore the retained engine's interface/checkpoint.
  [[nodiscard]] bool retainActivePublication();
  [[nodiscard]] bool updateStatus(const Request &request, std::string message,
                                  bool compiling,
                                  std::vector<BufferMapping> buffers = {},
                                  bool hasError = false);
  [[nodiscard]] bool matchesDesiredLocked(const Request &request) const;
  [[nodiscard]] bool stillCurrent(const Request &request) const;
  [[nodiscard]] static std::vector<FileStamp>
  capture(const std::vector<std::filesystem::path> &paths);
  [[nodiscard]] static std::vector<FileStamp>
  captureMetadata(const std::vector<std::filesystem::path> &paths);
  [[nodiscard]] static bool
  sameMetadata(const std::vector<FileStamp> &left,
               const std::vector<FileStamp> &right) noexcept;
  [[nodiscard]] static bool
  sameContents(const std::vector<FileStamp> &left,
               const std::vector<FileStamp> &right) noexcept;
  [[nodiscard]] static std::vector<std::filesystem::path>
  mergedPaths(std::vector<std::filesystem::path> first,
              const std::vector<std::filesystem::path> &second);
  [[nodiscard]] std::optional<std::vector<std::string>>
  changedBufferNames(const Request &request,
                     std::span<const std::filesystem::path> paths) const;
  void replaceBufferCache(std::span<const BufferFileSnapshot> files,
                          std::span<const FileStamp> stamps);
  void filesystemChanged(std::vector<std::filesystem::path> paths) noexcept;
  void refreshFilesystemWatcher();
  [[nodiscard]] bool watchedFilesChanged(
      const std::vector<std::filesystem::path> &paths,
      bool allowMetadataShortcut = false,
      std::vector<std::filesystem::path> *contentChanges = nullptr);

  Product product_;
  SpscSlot<PreparedEngine *> &replacements_;
  SpscSlot<PreparedEngine *> &retirements_;
  std::atomic<bool> &deactivateRequested_;
  BuildFunction buildFunction_;
  ProjectBuildFunction projectBuildFunction_;
  // Must support concurrent non-realtime reads and outlive the worker.
  ParameterSource parameterSource_;
  HostInterfaceChanged hostInterfaceChanged_;
  RetirementObserver retirementObserver_{};

  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::condition_variable prepared_;
  Request desired_;
  WorkerStatus status_;
  std::vector<std::weak_ptr<const EnginePublication>> publications_;
  PersistedProjectState publishedProjectState_;
  bool pendingBufferClear_{};
  // Belongs to the checkpoint, so survives superseding a pending request.
  std::shared_ptr<SeedValues> publishedSeedValues_;
  HostParameterValues publishedValues_;
  HostParameterValues editorDefaults_;
  bool stopping_{};
  bool forceRebuild_{};
  bool retirementCollectionRequested_{};
  bool workerStopped_{};
  std::atomic<bool> projectStateChanged_{};
  std::atomic<bool> hasPreparedEngine_{};
  std::atomic<int> latencySamples_{};
  std::atomic<bool> hasPendingSeedValues_{};
  std::atomic<std::uint64_t> publishedStatusRevision_{};
  std::atomic<std::uint64_t> requestGeneration_{};
  std::atomic<std::uint64_t> activeGeneration_{};

  FilesystemWatcher filesystemWatcher_;
  std::vector<std::filesystem::path> pendingFilesystemChanges_;
  std::vector<std::filesystem::path> filesystemFallbackPaths_;
  std::chrono::steady_clock::time_point lastFilesystemChange_{};
  std::uint64_t filesystemChangeSerial_{};
  std::vector<std::filesystem::path> watchedPaths_;
  std::vector<std::filesystem::path> successfulPaths_;
  std::vector<FileStamp> watchedStamp_;
  std::uint64_t completedGeneration_{};
  // Worker-owned immutable code; live instances retain their own shared owner.
  std::shared_ptr<const CompileResult> compilation_;
  std::filesystem::path compilationPath_;
  std::vector<CachedBufferFile> bufferFiles_;
  bool compilationFromImage_{};
  // Linked paths still supplied by the cached image rather than file decoding.
  std::vector<BufferFileBinding> imageBufferBindings_;
  // Start the thread only after all of its state has been initialized.
  std::thread thread_;
};

} // namespace onda::plugin
