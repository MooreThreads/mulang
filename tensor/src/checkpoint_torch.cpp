#include "checkpoint_internal.hpp"
#include "profile.hpp"
#include <algorithm>
#include <deque>
#include <filesystem>
#include <memory>
#include <minizip/unzip.h>
#include <minizip/zip.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

namespace mulang_tensor::checkpoint {
namespace {
class Archive {
  unzFile zip_ = nullptr;
  struct File {
    unz64_file_pos position;
    uint64_t size;
  };
  std::unordered_map<std::string, File> files_;

public:
  std::string prefix;
  explicit Archive(const std::string &path) {
    ProfileScope timing("checkpoint.zip_directory");
    zip_ = unzOpen64(path.c_str());
    require(zip_, "checkpoint is missing, truncated, or not a supported "
                  "PyTorch ZIP (legacy pickle unsupported)");
    try {
      unz_global_info64 global{};
      require(unzGetGlobalInfo64(zip_, &global) == UNZ_OK,
              "invalid checkpoint ZIP directory");
      require(global.number_entry <= 200000, "too many checkpoint ZIP entries");
      uint64_t total = 0;
      bool found = false;
      int status = unzGoToFirstFile(zip_);
      for (uint64_t i = 0; i < global.number_entry; ++i) {
        require(status == UNZ_OK, "checkpoint ZIP directory is truncated");
        unz_file_info64 info{};
        require(unzGetCurrentFileInfo64(zip_, &info, nullptr, 0, nullptr, 0,
                                        nullptr, 0) == UNZ_OK,
                "invalid checkpoint ZIP entry");
        require(info.size_filename <= 4096 &&
                    info.uncompressed_size <= max_bytes - total,
                "checkpoint ZIP is too large");
        total += info.uncompressed_size;
        std::string name(info.size_filename + 1, '\0');
        require(unzGetCurrentFileInfo64(zip_, &info, name.data(), name.size(),
                                        nullptr, 0, nullptr, 0) == UNZ_OK,
                "invalid checkpoint ZIP name");
        name.resize(info.size_filename);
        File file{};
        file.size = info.uncompressed_size;
        require(unzGetFilePos64(zip_, &file.position) == UNZ_OK,
                "invalid checkpoint ZIP position");
        require(files_.emplace(name, file).second,
                "duplicate checkpoint ZIP member");
        if (name == "data.pkl" ||
            (name.size() >= 9 && name.substr(name.size() - 9) == "/data.pkl")) {
          require(!found, "multiple pickle roots in checkpoint");
          found = true;
          prefix = name.substr(0, name.size() - 8);
        }
        status = unzGoToNextFile(zip_);
      }
      require(found, "checkpoint has no data.pkl state_dict");
    } catch (...) {
      unzClose(zip_);
      zip_ = nullptr;
      throw;
    }
  }
  ~Archive() {
    if (zip_)
      unzClose(zip_);
  }
  Archive(const Archive &) = delete;
  Archive &operator=(const Archive &) = delete;
  bool contains(const std::string &name) const {
    return files_.find(name) != files_.end();
  }
  std::string read(const std::string &name, uint64_t limit = max_bytes) {
    ProfileScope timing("checkpoint.read_member");
    auto file = files_.find(name);
    require(file != files_.end(), "checkpoint storage member is missing");
    require(file->second.size <= limit, "checkpoint ZIP member exceeds limit");
    require(unzGoToFilePos64(zip_, &file->second.position) == UNZ_OK &&
                unzOpenCurrentFile(zip_) == UNZ_OK,
            "cannot read checkpoint ZIP member");
    std::string data;
    try {
      data.resize(file->second.size);
      size_t position = 0;
      while (position < data.size()) {
        const auto count = std::min<size_t>(data.size() - position, 1048576);
        const int got = unzReadCurrentFile(zip_, data.data() + position, count);
        require(got > 0, "checkpoint ZIP member is truncated");
        position += got;
      }
    } catch (...) {
      unzCloseCurrentFile(zip_);
      throw;
    }
    require(unzCloseCurrentFile(zip_) == UNZ_OK,
            "checkpoint ZIP checksum mismatch");
    return data;
  }
};
enum class Kind {
  None,
  Integer,
  String,
  Global,
  Tuple,
  List,
  Dict,
  Storage,
  Tensor,
  Mark
};
struct Node {
  explicit Node(Kind value) : kind(value) {}
  Kind kind;
  int64_t integer = 0;
  std::string text;
  std::vector<size_t> items;
  std::vector<std::pair<size_t, size_t>> entries;
  uint32_t dtype = 0;
  size_t storage = 0;
  uint64_t count = 0, offset = 0;
  std::vector<int64_t> dims, strides;
};
class Pickle {
  std::string_view data_;
  size_t position_ = 0;
  std::deque<Node> nodes_;
  std::vector<size_t> stack_;
  std::unordered_map<uint32_t, size_t> memo_;
  size_t add(Node value) {
    require(nodes_.size() < 1000000, "checkpoint pickle has too many values");
    nodes_.push_back(std::move(value));
    return nodes_.size() - 1;
  }
  void push(Node value) { stack_.push_back(add(std::move(value))); }
  size_t pop() {
    require(!stack_.empty(), "invalid pickle stack");
    auto result = stack_.back();
    stack_.pop_back();
    return result;
  }
  size_t mark() const {
    for (size_t i = stack_.size(); i > 0; --i)
      if (nodes_[stack_[i - 1]].kind == Kind::Mark)
        return i - 1;
    throw std::invalid_argument("pickle MARK is missing");
  }
  uint64_t uint(size_t size) { return read_uint(data_, position_, size); }
  std::string string(size_t size) {
    return std::string(take(data_, position_, size));
  }
  std::string line() {
    auto end = data_.find('\n', position_);
    require(end != std::string_view::npos, "pickle line is truncated");
    auto text = string(end - position_);
    ++position_;
    return text;
  }
  const std::string &text(size_t id) const {
    require(nodes_[id].kind == Kind::String, "pickle string expected");
    return nodes_[id].text;
  }
  int64_t integer(size_t id) const {
    require(nodes_[id].kind == Kind::Integer, "pickle integer expected");
    return nodes_[id].integer;
  }
  std::vector<int64_t> dimensions(size_t id) const {
    const auto &tuple = nodes_[id];
    require(tuple.kind == Kind::Tuple && tuple.items.size() <= 64,
            "invalid tensor shape or stride");
    std::vector<int64_t> values;
    for (auto item : tuple.items) {
      auto value = integer(item);
      require(value >= 0, "negative tensor shape or stride");
      values.push_back(value);
    }
    return values;
  }
  void tuple(size_t count, Kind kind = Kind::Tuple) {
    require(count <= stack_.size(), "invalid pickle tuple");
    Node value(kind);
    value.items.assign(stack_.end() - count, stack_.end());
    stack_.resize(stack_.size() - count);
    push(std::move(value));
  }
  void set(size_t dict, size_t key, size_t value) {
    require(nodes_[dict].kind == Kind::Dict, "pickle dictionary expected");
    const auto &name = text(key);
    for (auto &entry : nodes_[dict].entries)
      if (text(entry.first) == name) {
        entry.second = value;
        return;
      }
    nodes_[dict].entries.emplace_back(key, value);
  }
  void global(std::string name) {
    static const std::unordered_set<std::string> allowed = {
        "collections\nOrderedDict",
        "torch\nFloatStorage",
        "torch\nDoubleStorage",
        "torch\nLongStorage",
        "torch\nBoolStorage",
        "torch._utils\n_rebuild_tensor",
        "torch._utils\n_rebuild_tensor_v2",
        "torch._utils\n_rebuild_parameter",
        "torch._utils\n_rebuild_parameter_with_state"};
    if (!allowed.count(name))
      throw std::invalid_argument("unsupported checkpoint pickle global: " +
                                  name);
    Node value(Kind::Global);
    value.text = std::move(name);
    push(std::move(value));
  }
  uint32_t storage_dtype(size_t id) const {
    require(nodes_[id].kind == Kind::Global, "storage dtype global expected");
    const auto &type = nodes_[id].text;
    if (type == "torch\nFloatStorage")
      return MLG_TENSOR_F32;
    if (type == "torch\nDoubleStorage")
      return MLG_TENSOR_F64;
    if (type == "torch\nLongStorage")
      return MLG_TENSOR_I64;
    if (type == "torch\nBoolStorage")
      return MLG_TENSOR_BOOL;
    throw std::invalid_argument("unsupported checkpoint storage dtype");
  }
  void persistent() {
    const auto id = pop();
    const auto &args = nodes_[id];
    require(args.kind == Kind::Tuple && args.items.size() == 5,
            "invalid storage persistent ID");
    require(text(args.items[0]) == "storage",
            "unsupported pickle persistent ID");
    Node value(Kind::Storage);
    value.dtype = storage_dtype(args.items[1]);
    value.text = text(args.items[2]);
    text(args.items[3]);
    require(!value.text.empty() &&
                value.text.find_first_not_of("0123456789") == std::string::npos,
            "unsupported storage key");
    const auto count = integer(args.items[4]);
    require(count >= 0 && uint64_t(count) <= max_bytes / width(value.dtype),
            "checkpoint storage is too large");
    value.count = count;
    push(std::move(value));
  }
  void reduce() {
    const auto arguments = pop(), function = pop();
    const auto &args = nodes_[arguments];
    require(nodes_[function].kind == Kind::Global && args.kind == Kind::Tuple,
            "invalid checkpoint REDUCE");
    const auto name = nodes_[function].text;
    if (name == "collections\nOrderedDict") {
      Node value(Kind::Dict);
      const auto id = add(std::move(value));
      if (!args.items.empty()) {
        require(args.items.size() == 1 &&
                    (nodes_[args.items[0]].kind == Kind::List ||
                     nodes_[args.items[0]].kind == Kind::Tuple),
                "invalid OrderedDict arguments");
        for (auto pair : nodes_[args.items[0]].items) {
          require(nodes_[pair].kind == Kind::Tuple &&
                      nodes_[pair].items.size() == 2,
                  "invalid OrderedDict pair");
          set(id, nodes_[pair].items[0], nodes_[pair].items[1]);
        }
      }
      stack_.push_back(id);
      return;
    }
    if (name == "torch._utils\n_rebuild_parameter" ||
        name == "torch._utils\n_rebuild_parameter_with_state") {
      require(!args.items.empty() && nodes_[args.items[0]].kind == Kind::Tensor,
              "invalid Parameter arguments");
      stack_.push_back(args.items[0]);
      return;
    }
    require(name == "torch._utils\n_rebuild_tensor" ||
                name == "torch._utils\n_rebuild_tensor_v2",
            "unsupported checkpoint reducer");
    require(args.items.size() >= 4 && args.items.size() <= 7 &&
                nodes_[args.items[0]].kind == Kind::Storage,
            "invalid tensor rebuild arguments");
    Node value(Kind::Tensor);
    value.storage = args.items[0];
    const auto offset = integer(args.items[1]);
    require(offset >= 0, "negative tensor storage offset");
    value.offset = offset;
    value.dims = dimensions(args.items[2]);
    value.strides = dimensions(args.items[3]);
    require(value.dims.size() == value.strides.size(),
            "tensor shape/stride rank mismatch");
    push(std::move(value));
  }

public:
  explicit Pickle(std::string_view data) : data_(data) {}
  std::vector<Entry> read(Archive &archive, bool big_endian) {
    size_t operations = 0;
    while (position_ < data_.size()) {
      require(++operations <= 4000000, "checkpoint pickle is too complex");
      const auto op = uint(1);
      switch (op) {
      case 0x80: {
        auto protocol = uint(1);
        require(protocol >= 2 && protocol <= 5, "unsupported pickle protocol");
        break;
      }
      case 0x95: {
        const auto size = uint(8);
        require(size <= data_.size() - position_, "pickle FRAME is truncated");
        break;
      }
      case '(':
        push(Node(Kind::Mark));
        break;
      case 'N':
        push(Node(Kind::None));
        break;
      case 'K':
      case 'M':
      case 'J':
      case 0x88:
      case 0x89: {
        Node n(Kind::Integer);
        if (op == 'J') {
          auto bits = uint(4);
          int32_t v = static_cast<uint32_t>(bits);
          n.integer = v;
        } else
          n.integer = op == 0x88 ? 1 : op == 0x89 ? 0 : uint(op == 'K' ? 1 : 2);
        push(std::move(n));
        break;
      }
      case 0x8a:
      case 0x8b: {
        auto size = uint(op == 0x8a ? 1 : 4);
        require(size <= 8, "pickle integer exceeds Int64");
        auto value = uint(size);
        if (size && size < 8 && (value & (UINT64_C(1) << (size * 8 - 1))))
          value |= UINT64_MAX << (size * 8);
        Node n(Kind::Integer);
        std::memcpy(&n.integer, &value, 8);
        push(std::move(n));
        break;
      }
      case 'X':
      case 0x8c:
      case 0x8d:
      case 'T':
      case 'U':
      case 'B':
      case 'C': {
        const auto size = uint(op == 0x8c || op == 'U' || op == 'C' ? 1
                               : op == 0x8d                         ? 8
                                                                    : 4);
        Node n(Kind::String);
        n.text = string(size);
        push(std::move(n));
        break;
      }
      case 'c': {
        auto module = line();
        auto name = line();
        global(module + "\n" + name);
        break;
      }
      case 0x93: {
        auto name = pop(), module = pop();
        global(text(module) + "\n" + text(name));
        break;
      }
      case ')':
        push(Node(Kind::Tuple));
        break;
      case 0x85:
      case 0x86:
      case 0x87:
        tuple(op - 0x84);
        break;
      case 't':
      case 'l': {
        const auto m = mark();
        Node n(op == 't' ? Kind::Tuple : Kind::List);
        n.items.assign(stack_.begin() + m + 1, stack_.end());
        stack_.resize(m);
        push(std::move(n));
        break;
      }
      case '}':
        push(Node(Kind::Dict));
        break;
      case ']':
        push(Node(Kind::List));
        break;
      case 'd': {
        const auto m = mark();
        require((stack_.size() - m - 1) % 2 == 0, "invalid pickle DICT");
        const auto id = add(Node(Kind::Dict));
        for (size_t i = m + 1; i < stack_.size(); i += 2)
          set(id, stack_[i], stack_[i + 1]);
        stack_.resize(m);
        stack_.push_back(id);
        break;
      }
      case 's': {
        auto value = pop(), key = pop();
        require(!stack_.empty(), "invalid pickle SETITEM");
        set(stack_.back(), key, value);
        break;
      }
      case 'u': {
        const auto m = mark();
        require(m > 0 && (stack_.size() - m - 1) % 2 == 0,
                "invalid pickle SETITEMS");
        for (size_t i = m + 1; i < stack_.size(); i += 2)
          set(stack_[m - 1], stack_[i], stack_[i + 1]);
        stack_.resize(m);
        break;
      }
      case 'a': {
        auto value = pop();
        require(!stack_.empty() && nodes_[stack_.back()].kind == Kind::List,
                "invalid pickle APPEND");
        nodes_[stack_.back()].items.push_back(value);
        break;
      }
      case 'e': {
        const auto m = mark();
        require(m > 0 && nodes_[stack_[m - 1]].kind == Kind::List,
                "invalid pickle APPENDS");
        auto &list = nodes_[stack_[m - 1]].items;
        list.insert(list.end(), stack_.begin() + m + 1, stack_.end());
        stack_.resize(m);
        break;
      }
      case 'q':
      case 'r':
      case 0x94: {
        const auto index = op == 0x94 ? memo_.size() : uint(op == 'q' ? 1 : 4);
        require(!stack_.empty() && memo_.size() < 1000000,
                "invalid pickle memo");
        memo_[index] = stack_.back();
        break;
      }
      case 'h':
      case 'j': {
        auto index = uint(op == 'h' ? 1 : 4);
        auto entry = memo_.find(index);
        require(entry != memo_.end(), "pickle memo entry is missing");
        stack_.push_back(entry->second);
        break;
      }
      case 'Q':
        persistent();
        break;
      case 'R':
        reduce();
        break;
      case 'b': {
        auto attrs = pop();
        require(!stack_.empty() && nodes_[attrs].kind == Kind::Dict &&
                    (nodes_[stack_.back()].kind == Kind::Dict ||
                     nodes_[stack_.back()].kind == Kind::Tensor),
                "unsupported pickle BUILD");
        break;
      }
      case '.': {
        require(position_ == data_.size() && stack_.size() == 1 &&
                    nodes_[stack_.back()].kind == Kind::Dict,
                "checkpoint must contain a tensor state_dict");
        return materialize(archive, nodes_[stack_.back()], big_endian);
      }
      default:
        throw std::invalid_argument("unsupported checkpoint pickle opcode: " +
                                    std::to_string(op));
      }
      require(stack_.size() <= 1000000,
              "checkpoint pickle stack exceeds limit");
    }
    throw std::invalid_argument("checkpoint pickle is truncated");
  }

private:
  std::vector<Entry> materialize(Archive &archive, const Node &root,
                                 bool big_endian) {
    require(root.entries.size() <= 100000, "too many checkpoint entries");
    std::vector<Entry> entries;
    std::unordered_map<std::string, std::string> storages;
    uint64_t total = 0;
    for (const auto &pair : root.entries) {
      const auto name = text(pair.first);
      require(utf8(name), "checkpoint key must be UTF-8");
      const auto &tensor = nodes_[pair.second];
      require(tensor.kind == Kind::Tensor,
              "checkpoint state_dict values must be dense Tensors");
      const auto &storage = nodes_[tensor.storage];
      auto found = storages.find(storage.text);
      if (found == storages.end())
        found = storages
                    .emplace(storage.text, archive.read(archive.prefix +
                                                        "data/" + storage.text))
                    .first;
      const auto bytes = width(storage.dtype);
      require(found->second.size() == storage.count * bytes,
              "checkpoint storage byte count mismatch");
      Tensor value;
      value.dtype = storage.dtype;
      value.dims = tensor.dims;
      const auto count = elements(value.dims);
      require(count <= (max_bytes - total) / bytes,
              "checkpoint tensor values are too large");
      total += count * bytes;
      if (count) {
        uint64_t last = tensor.offset;
        for (size_t i = 0; i < value.dims.size(); ++i) {
          const auto extent = uint64_t(value.dims[i] - 1),
                     step = uint64_t(tensor.strides[i]);
          require(!step || extent <= (UINT64_MAX - last) / step,
                  "checkpoint tensor stride overflow");
          last += extent * step;
        }
        require(last < storage.count,
                "checkpoint tensor exceeds storage bounds");
      }
      value.data.resize(count * bytes);
      for (size_t i = 0; i < count; ++i) {
        size_t linear = i;
        uint64_t offset = tensor.offset;
        for (size_t axis = value.dims.size(); axis > 0; --axis) {
          offset += (linear % value.dims[axis - 1]) * tensor.strides[axis - 1];
          linear /= value.dims[axis - 1];
        }
        std::memcpy(value.data.data() + i * bytes,
                    found->second.data() + offset * bytes, bytes);
      }
      if (big_endian)
        reverse_elements(value.data, bytes);
      entries.push_back({name, std::move(value)});
    }
    return entries;
  }
};
void pickle_string(std::string &out, std::string_view value) {
  require(value.size() <= UINT32_MAX, "checkpoint key is too long");
  out += 'X';
  append_uint(out, value.size(), 4);
  out += value;
}
void pickle_int(std::string &out, int64_t value) {
  if (value >= 0 && value <= 255) {
    out += 'K';
    append_uint(out, value, 1);
  } else if (value >= 0 && value <= 65535) {
    out += 'M';
    append_uint(out, value, 2);
  } else if (value >= INT32_MIN && value <= INT32_MAX) {
    out += 'J';
    append_uint(out, static_cast<uint32_t>(value), 4);
  } else {
    std::string bytes;
    append_uint(bytes, static_cast<uint64_t>(value), 8);
    while (bytes.size() > 1 && ((uint8_t(bytes.back()) == 0 &&
                                 !(uint8_t(bytes[bytes.size() - 2]) & 128)) ||
                                (uint8_t(bytes.back()) == 255 &&
                                 (uint8_t(bytes[bytes.size() - 2]) & 128))))
      bytes.pop_back();
    out += char(0x8a);
    out += char(bytes.size());
    out += bytes;
  }
}
void pickle_tuple(std::string &out, const std::vector<int64_t> &values) {
  out += '(';
  for (auto value : values)
    pickle_int(out, value);
  out += 't';
}
std::string make_pickle(const std::vector<Entry> &entries) {
  std::string out("\x80\x02", 2);
  out += "ccollections\nOrderedDict\n)R(";
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto &tensor = entries[i].tensor;
    pickle_string(out, entries[i].name);
    out += "ctorch._utils\n_rebuild_tensor_v2\n((";
    pickle_string(out, "storage");
    const char *types[] = {"FloatStorage", "DoubleStorage", "LongStorage",
                           "BoolStorage"};
    width(tensor.dtype);
    out += "ctorch\n";
    out += types[tensor.dtype];
    out += '\n';
    pickle_string(out, std::to_string(i));
    pickle_string(out, "cpu");
    pickle_int(out, elements(tensor.dims));
    out += "tQ";
    pickle_int(out, 0);
    pickle_tuple(out, tensor.dims);
    std::vector<int64_t> strides(tensor.dims.size());
    uint64_t step = 1;
    for (size_t axis = tensor.dims.size(); axis > 0; --axis) {
      strides[axis - 1] = step;
      require(!tensor.dims[axis - 1] ||
                  step <= INT64_MAX / uint64_t(tensor.dims[axis - 1]),
              "checkpoint stride overflow");
      step *= tensor.dims[axis - 1];
    }
    pickle_tuple(out, strides);
    out += char(0x89);
    out += "ccollections\nOrderedDict\n)RtR";
  }
  out += "u.";
  return out;
}
void write_member(zipFile zip, const std::string &name,
                  const std::string &value) {
  require(zipOpenNewFileInZip64(zip, name.c_str(), nullptr, nullptr, 0, nullptr,
                                0, nullptr, 0, 0, 1) == ZIP_OK,
          "cannot create checkpoint ZIP member");
  size_t p = 0;
  while (p < value.size()) {
    const auto count = std::min<size_t>(value.size() - p, 1048576);
    require(zipWriteInFileInZip(zip, value.data() + p, count) == ZIP_OK,
            "cannot write checkpoint ZIP member");
    p += count;
  }
  require(zipCloseFileInZip(zip) == ZIP_OK,
          "cannot finish checkpoint ZIP member");
}
} // namespace
void save_pt(const std::vector<Entry> &entries, const std::string &path) {
  const auto pickle = make_pickle(entries);
  std::string temporary = path + ".tmp.XXXXXX";
  std::vector<char> filename(temporary.begin(), temporary.end());
  filename.push_back(0);
  int fd = mkstemp(filename.data());
  require(fd >= 0, "cannot create checkpoint temporary file");
  close(fd);
  temporary = filename.data();
  zipFile zip = nullptr;
  try {
    zip = zipOpen64(temporary.c_str(), APPEND_STATUS_CREATE);
    require(zip, "cannot create checkpoint ZIP");
    write_member(zip, "archive/data.pkl", pickle);
    write_member(zip, "archive/byteorder", "little");
    write_member(zip, "archive/version", "3\n");
    for (size_t i = 0; i < entries.size(); ++i)
      write_member(zip, "archive/data/" + std::to_string(i),
                   entries[i].tensor.data);
    const auto status = zipClose(zip, nullptr);
    zip = nullptr;
    require(status == ZIP_OK, "cannot close checkpoint ZIP");
    std::filesystem::rename(temporary, path);
  } catch (...) {
    if (zip)
      zipClose(zip, nullptr);
    unlink(temporary.c_str());
    throw;
  }
}
std::vector<Entry> load_pt(const std::string &path) {
  ProfileScope timing("checkpoint.read_decode");
  Archive archive(path);
  bool big = false;
  if (archive.contains(archive.prefix + "byteorder")) {
    auto order = archive.read(archive.prefix + "byteorder", 16);
    require(order == "little" || order == "big",
            "unsupported checkpoint byte order");
    big = order == "big";
  }
  auto pickle = archive.read(archive.prefix + "data.pkl", UINT64_C(64) << 20);
  return Pickle(pickle).read(archive, big);
}
} // namespace mulang_tensor::checkpoint
