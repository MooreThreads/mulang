#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mulang_vm/external_module.hpp"
#include "mulang_vm/heap.hpp"
#include "mulang_vm/image.hpp"
#include "mulang_vm/resource.hpp"

namespace mulang_vm {

class VmError : public std::runtime_error {
 public:
  explicit VmError(const std::string& message) : std::runtime_error(message) {}
};

struct ChannelLimits {
  std::size_t inbox_capacity = 8;
  std::size_t outbox_capacity = 8;
  std::size_t max_message_bytes = 1024 * 1024;
  std::size_t max_queued_bytes = 1024 * 1024;
};

class VM {
 public:
  enum class TaskStatus { Completed, Cancelled, Failed };
  struct TaskResult {
    TaskStatus status = TaskStatus::Failed;
    std::string error;
    std::string error_kind;
  };
  struct TaskHandle {
    std::uint64_t id = 0;
    std::uint64_t runtime = 0;
    std::shared_ptr<const RecordObj::Endpoint> lease;
    explicit operator bool() const { return id != 0; }
  };
  struct MessageResult {
    enum class Kind { Message, Empty, Closed, Cancelled };
    Kind kind = Kind::Empty;
    ObjPtr value = nullptr;
  };
  enum class SendOutcome { Ok, WouldBlock, Closed, Cancelled };

  VM();
  explicit VM(const GcOptions& options);
  ~VM();
  VM(const VM&) = delete;
  VM& operator=(const VM&) = delete;

  ObjPtr execute(const BytecodeImage& image);

  // Embedding API: begin initializes globals and the main mutator, spawn starts
  // a named code object on its own mutator, and end cancels and joins any
  // remaining tasks before detaching the main mutator.  begin/end must be
  // called on the same thread.
  void begin(const BytecodeImage& image);
  ObjPtr run_main();
  TaskHandle spawn(std::uint32_t code_id, ObjPtr initial = nullptr);
  TaskResult join(TaskHandle task);
  void cancel(TaskHandle task);
  bool cancelled(TaskHandle task);
  std::string task_error(TaskHandle task);
  // Provisional channels: messages are deep-copied graphs of ordinary values.
  bool send(TaskHandle task, ObjPtr value, bool blocking = true);
  bool emit(TaskHandle context, ObjPtr value, bool blocking = true);
  MessageResult receive(TaskHandle context, bool blocking = true);
  MessageResult recv(TaskHandle task, bool blocking = true);
  void close_input(TaskHandle task);
  void end();

 private:
  enum class TaskState { Running, Completed, Cancelled, Failed };
  enum class GlobalSlotKind { Data, Code, External };

  struct Frame : OopIterator {
    Frame(
        const CodeObject* code_value,
        std::size_t pc_value,
        std::vector<ObjPtr> registers_value,
        std::uint16_t return_dst_value)
        : code(code_value),
          pc(pc_value),
          registers(std::move(registers_value)),
          return_dst(return_dst_value) {}

    const CodeObject* code;
    std::size_t pc;
    std::vector<ObjPtr> registers;
    std::uint16_t return_dst;
    ObjPtr ad_scope = nullptr; // callback continuation, scanned with this frame

    void oops_do(OopClosure* closure) override;
  };

  struct Channel {
    struct Entry {
      ObjPtr value = nullptr;
      std::size_t bytes = 0;
    };
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<Entry> messages;
    std::size_t bytes = 0;
    std::size_t reserved = 0;
    std::size_t reserved_bytes = 0;
    std::size_t capacity = 8;
    std::size_t max_bytes = 1024 * 1024;
    std::size_t max_message_bytes = 1024 * 1024;
    bool closed = false;
  };

  struct Task {
    std::uint64_t id = 0;
    bool is_main = false;
    std::atomic<bool> cancel_requested{false};
    std::atomic<TaskState> state{TaskState::Running};
    std::mutex mutex;
    std::mutex join_mutex;
    std::condition_variable done;
    std::string error;
    std::string error_kind;
    std::vector<Frame> frames;
    ObjPtr initial = nullptr;
    std::uint32_t code_id = 0;
    std::thread thread;
    std::mutex start_mutex;
    std::condition_variable start_changed;
    bool ready = false, unwrap_initial = false;
    std::vector<std::shared_ptr<Capability>> start_moves;
    std::uint64_t parent = 0;
    std::shared_ptr<std::atomic<std::size_t>> leases = std::make_shared<std::atomic<std::size_t>>(0);
    std::vector<std::uint64_t> children;
    std::atomic<bool> published{false};
    std::shared_ptr<Channel> inbox;
    std::shared_ptr<Channel> outbox;
  };

  struct Runtime {
    using DeviceLaunch = int (*)(const void *const *, int);
    struct DeviceModule {
      void *handle = nullptr;
      DeviceLaunch launch = nullptr;
      std::string path;
    };
    const BytecodeImage* image = nullptr;
    std::unordered_map<std::uint32_t, const CodeObject*> code_map;
    std::unordered_map<std::uint32_t, const RecordType*> record_type_map;
    std::vector<ObjPtr> globals;
    // One rooted object per zero-field constructor, indexed like record_types.
    // Initialized before any task starts and shared by constructor calls.
    std::vector<ObjPtr> constructor_singletons;
    std::vector<GlobalSlotKind> global_kinds;
    std::unordered_map<std::uint64_t, std::shared_ptr<Task>> tasks;
    std::mutex tasks_mutex;
    // Initial task payloads are rooted here from spawn until the child has
    // installed them in its first frame.
    std::vector<ObjPtr*> pending_roots;
    std::mutex pending_mutex;
    std::uint64_t next_task_id = 1;
    std::uint64_t epoch = 0;
    std::size_t active_tasks = 0;
    std::size_t max_tasks = 256;
    std::shared_ptr<ResourceBudget> resources = std::make_shared<ResourceBudget>();
    std::unique_ptr<TaskAccessScope> main_access;
    std::mutex resources_mutex;
    std::unordered_map<std::uint64_t, std::weak_ptr<ResourceState>> native_states;
    std::unordered_map<std::uint32_t, DeviceModule> device_modules;
    std::size_t native_allocations = 0;
    std::vector<std::weak_ptr<ResourceState>> owned_resources;
    std::shared_ptr<Task> main_task;
    std::unique_ptr<MutatorSession> main_session;
    // Guarded by tasks_mutex; shutdown freezes the set of tasks to join.
    bool closing = false;
  };

  static const CodeObject& require_code(
      const BytecodeImage& image,
      const std::unordered_map<std::uint32_t, const CodeObject*>& code_map,
      std::uint32_t code_id);
  static const RecordType& require_record_type(
      const BytecodeImage& image,
      const std::unordered_map<std::uint32_t, const RecordType*>& record_type_map,
      std::uint32_t type_id);
  static const MethodEntry* find_method(
      const TypeObj& type_obj,
      std::uint32_t method_name_sid,
      std::uint32_t overload_key);
  static ObjPtr materialize_const(
      Heap& heap,
      const BytecodeImage& image,
      const ConstValue& constant);
  static ObjPtr make_default_value(Heap& heap, DefaultValueKind kind);
  static void roots_do(OopClosure* closure, std::vector<ObjPtr>& globals, std::vector<Frame>& frames);
  static std::vector<ObjPtr*> collect_roots(std::vector<ObjPtr>& globals, std::vector<Frame>& frames);
  static void maybe_collect(Heap& heap, std::vector<ObjPtr>& globals, std::vector<Frame>& frames);
  static bool is_truthy(ObjPtr obj);
  static std::int64_t expect_int(ObjPtr obj);
  static float expect_float(ObjPtr obj);
  static double expect_double(ObjPtr obj);
  static std::string expect_string(ObjPtr obj);
  static std::string format_percent_string(ObjPtr format_obj, ObjPtr args_obj);

  void initialize_globals(Runtime& runtime);
  ObjPtr run_code(Runtime& runtime, Task& task, std::uint32_t code_id, std::vector<ObjPtr> args);
  std::shared_ptr<Task> spawn_task(
      Runtime& runtime, Task* parent, std::uint32_t code_id, ObjPtr initial, bool copy_initial = true,
      const ChannelLimits& limits = ChannelLimits{});
  void start_task(Task& task, bool publish);
  ObjPtr copy_task_initial(ObjPtr value);
  void freeze_task_initial(ObjPtr value);
  ObjPtr make_resource(Runtime& runtime, Task& task, ObjPtr value, bool shared);
  ObjPtr resource_get(ObjPtr value);
  ObjPtr resource_copy(ObjPtr value);
  std::vector<std::shared_ptr<Capability>> resource_moves(ObjPtr value);
  void commit_resources(const std::vector<std::shared_ptr<Capability>>& moves, std::uint64_t owner);
  void release_task(Runtime& runtime, TaskHandle handle);
  ObjPtr resident_result(Runtime& runtime, Task& task, const std::string& name, std::uint64_t id);
  void pin_resident(ResourceState& state, const NativeHandleObj& value, bool shared);
  void track_resource(Runtime& runtime, const std::shared_ptr<ResourceState>& state);
  void finish_resources(Runtime& runtime, std::uint64_t owner);
  void discard_resources(ObjPtr value);
  ObjPtr make_task_record(Runtime& runtime, std::uint64_t id);
  ObjPtr make_task_context(Runtime& runtime, std::uint64_t id);
  static std::uint64_t task_id_of(Runtime& runtime, Task& caller, ObjPtr value, bool context);
  void validate_handle(TaskHandle handle) const;
  void finish_children(Runtime& runtime, Task& parent);
  void reap_tasks(Runtime& runtime);
  static void append_pending_roots(Runtime& runtime, std::vector<ObjPtr*>& roots);
  static void append_channel_roots(Runtime& runtime, std::vector<ObjPtr*>& roots);
  static std::vector<ObjPtr*> task_roots(Runtime& runtime, Task& task);
  std::shared_ptr<Task> find_task(Runtime& runtime, std::uint64_t id);
  ObjPtr copy_message(ObjPtr value, std::size_t& bytes, std::size_t limit = 1024 * 1024);
  std::size_t message_size(ObjPtr value, std::size_t limit);
  SendOutcome send_message(TaskHandle handle, ObjPtr value, bool blocking, bool outbound, Task* caller);
  MessageResult receive_message(TaskHandle handle, bool blocking, bool outbound, Task* caller);
  SendOutcome channel_send(Task& task, Channel& channel, ObjPtr value, bool blocking, Task* caller);
  MessageResult channel_receive(Task& task, Channel& channel, bool blocking, Task* caller);
  void close_channel(Channel& channel);
  ObjPtr make_message_record(Runtime& runtime, MessageResult::Kind kind, ObjPtr value);
  ObjPtr make_empty_payload(Runtime& runtime);
  ObjPtr make_task_variant(Runtime& runtime, const std::string& name, std::vector<ObjPtr> fields);
  ObjPtr make_task_error(Runtime& runtime, const std::string& kind, const std::string& message);
  ObjPtr make_join_result(Runtime& runtime, const TaskResult& result);
  ChannelLimits channel_limits(Runtime& runtime, ObjPtr options);
  TaskResult join_task(Runtime& runtime, TaskHandle handle, Task* caller);
  void join_thread(Task& task, Task* caller = nullptr);
  void finalize_task(Runtime& runtime, Task& task, TaskState state, const std::string& error, const std::string& error_kind);

  std::unique_ptr<Runtime> runtime_;
  MetadataSpace metadata_space_;
  Heap heap_;
  ExternalModuleRegistry external_modules_;
};

}  // namespace mulang_vm
