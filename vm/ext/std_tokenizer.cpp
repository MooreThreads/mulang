#define PCRE2_CODE_UNIT_WIDTH 8
#include "mulang_vm/external_abi.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <limits>
#include <memory>
#include <pcre2.h>
#include <stdexcept>
#include <string>
#include <unicode/unorm2.h>
#include <unicode/ustring.h>
#include <unordered_map>
#include <vector>
namespace {
thread_local std::string storage, message;
bool fail(MLGExtError *error, const char *text) {
  message = text;
  error->message = message.c_str();
  return false;
}
struct PairHash {
  size_t operator()(const std::pair<std::string, std::string> &p) const {
    return std::hash<std::string>{}(p.first) ^
           (std::hash<std::string>{}(p.second) << 1);
  }
};
struct Reader {
  std::ifstream input;
  explicit Reader(const std::string &path) : input(path, std::ios::binary) {
    if (!input)
      throw std::runtime_error("cannot open tokenizer table");
    char magic[8]{};
    if (!input.read(magic, 8))
      throw std::runtime_error("truncated tokenizer table");
    if (std::string(magic, 8) != std::string("MLGBPE1\0", 8))
      throw std::runtime_error("invalid tokenizer table");
  }
  uint32_t integer() {
    unsigned char b[4];
    if (!input.read(reinterpret_cast<char *>(b), 4))
      throw std::runtime_error("truncated tokenizer table");
    return uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) |
           (uint32_t(b[3]) << 24);
  }
  std::string text() {
    const auto n = integer();
    if (n > 16777216)
      throw std::runtime_error("tokenizer entry too large");
    std::string s(n, '\0');
    if (n && !input.read(s.data(), n))
      throw std::runtime_error("truncated tokenizer entry");
    return s;
  }
};
std::string nfc(const std::string &text) {
  if (text.empty())
    return {};
  if (text.size() > INT32_MAX)
    throw std::invalid_argument("prompt too large");
  UErrorCode error = U_ZERO_ERROR;
  int32_t size = 0;
  u_strFromUTF8(nullptr, 0, &size, text.data(), text.size(), &error);
  if (error != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error))
    throw std::runtime_error("prompt must be UTF-8");
  error = U_ZERO_ERROR;
  std::vector<UChar> utf16(size);
  u_strFromUTF8(utf16.data(), size, nullptr, text.data(), text.size(), &error);
  if (U_FAILURE(error))
    throw std::runtime_error("invalid UTF-8 prompt");
  const auto *normalizer = unorm2_getNFCInstance(&error);
  int32_t length =
      unorm2_normalize(normalizer, utf16.data(), size, nullptr, 0, &error);
  if (error != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error))
    throw std::runtime_error("NFC normalization failed");
  error = U_ZERO_ERROR;
  std::vector<UChar> normalized(length);
  unorm2_normalize(normalizer, utf16.data(), size, normalized.data(), length,
                   &error);
  if (U_FAILURE(error))
    throw std::runtime_error("NFC normalization failed");
  int32_t bytes = 0;
  error = U_ZERO_ERROR;
  u_strToUTF8(nullptr, 0, &bytes, normalized.data(), length, &error);
  if (error != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error))
    throw std::runtime_error("UTF-8 conversion failed");
  error = U_ZERO_ERROR;
  std::string result(bytes, '\0');
  u_strToUTF8(result.data(), bytes, nullptr, normalized.data(), length, &error);
  if (U_FAILURE(error))
    throw std::runtime_error("UTF-8 conversion failed");
  return result;
}
struct Tokenizer {
  bool normalize = false;
  pcre2_code *expression = nullptr;
  std::unordered_map<std::string, int64_t> vocab;
  std::unordered_map<int64_t, std::string> pieces;
  std::unordered_map<std::pair<std::string, std::string>, uint32_t, PairHash>
      ranks;
  std::vector<std::pair<std::string, int64_t>> specials;
  explicit Tokenizer(const std::string &path) {
    Reader reader(path);
    const auto normalization = reader.integer();
    if (normalization > 1)
      throw std::runtime_error("unsupported tokenizer normalization");
    normalize = normalization != 0;
    const auto pattern = reader.text();
    int error = 0;
    PCRE2_SIZE position = 0;
    expression = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(pattern.data()),
                               pattern.size(), PCRE2_UTF | PCRE2_UCP, &error,
                               &position, nullptr);
    if (!expression)
      throw std::runtime_error("unsupported tokenizer split expression");
    try {
      auto size = reader.integer();
      if (size > 1000000)
        throw std::runtime_error("tokenizer vocabulary too large");
      for (uint32_t i = 0; i < size; ++i) {
        const auto id = reader.integer();
        const auto piece = reader.text();
        if (!vocab.emplace(piece, id).second ||
            !pieces.emplace(id, piece).second)
          throw std::runtime_error("duplicate tokenizer vocabulary entry");
      }
      size = reader.integer();
      if (size > 1000000)
        throw std::runtime_error("too many tokenizer merges");
      for (uint32_t i = 0; i < size; ++i) {
        auto left = reader.text(), right = reader.text();
        ranks.emplace(std::make_pair(std::move(left), std::move(right)), i);
      }
      size = reader.integer();
      if (size > 4096)
        throw std::runtime_error("too many special tokens");
      for (uint32_t i = 0; i < size; ++i) {
        auto id = reader.integer();
        auto text = reader.text();
        if (text.empty())
          throw std::runtime_error("empty special token");
        specials.emplace_back(text, id);
        pieces[id] = text;
      }
      for (int i = 0; i < 256; ++i)
        if (!vocab.count(std::string(1, char(i))))
          throw std::runtime_error("incomplete byte vocabulary");
      if (reader.input.peek() != EOF)
        throw std::runtime_error("tokenizer table has trailing bytes");
    } catch (...) {
      pcre2_code_free(expression);
      expression = nullptr;
      throw;
    }
  }
  ~Tokenizer() {
    if (expression)
      pcre2_code_free(expression);
  }
  void bpe(const std::string &text, std::vector<int64_t> &result) {
    std::vector<std::string> words;
    for (char ch : text)
      words.emplace_back(1, ch);
    while (words.size() > 1) {
      size_t best = words.size();
      uint32_t rank = UINT32_MAX;
      for (size_t i = 0; i + 1 < words.size(); ++i) {
        const auto p = ranks.find({words[i], words[i + 1]});
        if (p != ranks.end() && p->second < rank) {
          rank = p->second;
          best = i;
        }
      }
      if (best == words.size())
        break;
      words[best] += words[best + 1];
      words.erase(words.begin() + best + 1);
    }
    for (const auto &word : words) {
      auto found = vocab.find(word);
      if (found == vocab.end())
        throw std::runtime_error("BPE produced unknown token");
      result.push_back(found->second);
    }
  }
  void ordinary(const std::string &text, std::vector<int64_t> &result) {
    std::unique_ptr<pcre2_match_data, decltype(&pcre2_match_data_free)> match(
        pcre2_match_data_create_from_pattern(expression, nullptr),
        pcre2_match_data_free);
    if (!match)
      throw std::bad_alloc();
    size_t position = 0;
    while (position < text.size()) {
      const int code =
          pcre2_match(expression, reinterpret_cast<PCRE2_SPTR>(text.data()),
                      text.size(), position, 0, match.get(), nullptr);
      if (code < 0)
        throw std::runtime_error("tokenizer regex failed on prompt");
      const auto *spans = pcre2_get_ovector_pointer(match.get());
      if (spans[0] != position || spans[1] <= position)
        throw std::runtime_error("tokenizer split did not consume prompt");
      bpe(text.substr(position, spans[1] - position), result);
      position = spans[1];
    }
  }
  std::vector<int64_t> encode(const std::string &source) {
    const auto text = normalize ? nfc(source) : source;
    std::vector<int64_t> result;
    size_t position = 0;
    while (position < text.size()) {
      size_t next = text.size();
      const std::pair<std::string, int64_t> *token = nullptr;
      for (const auto &value : specials) {
        auto at = text.find(value.first, position);
        if (at < next ||
            (at == next && token && value.first.size() > token->first.size())) {
          next = at;
          token = &value;
        }
      }
      ordinary(text.substr(position, next - position), result);
      if (!token)
        break;
      result.push_back(token->second);
      position = next + token->first.size();
    }
    return result;
  }
};
thread_local std::unordered_map<int64_t, std::unique_ptr<Tokenizer>> tokenizers;
std::atomic<int64_t> next_id{1};
Tokenizer &get(int64_t id) {
  auto found = tokenizers.find(id);
  if (found == tokenizers.end())
    throw std::invalid_argument("unknown tokenizer handle");
  return *found->second;
}
bool open(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
          MLGExtError *error) {
  try {
    if (count != 1 || args[0].tag != MLG_EXT_STRING)
      throw std::invalid_argument("tokenizer path required");
    std::string path(args[0].as.string.data, args[0].as.string.length);
    if (path.find('\0') != std::string::npos)
      throw std::invalid_argument("tokenizer path contains NUL");
    auto value = std::make_unique<Tokenizer>(path);
    const auto id = next_id.fetch_add(1);
    tokenizers[id] = std::move(value);
    out->tag = MLG_EXT_I64;
    out->as.i64 = id;
    return true;
  } catch (const std::exception &e) {
    return fail(error, e.what());
  }
}
bool encode(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
            MLGExtError *error) {
  try {
    if (count != 2 || args[0].tag != MLG_EXT_I64 ||
        args[1].tag != MLG_EXT_STRING)
      throw std::invalid_argument("tokenizer encode arguments");
    const auto ids = get(args[0].as.i64)
                         .encode(std::string(args[1].as.string.data,
                                             args[1].as.string.length));
    storage = std::to_string(ids.size()) + "\n";
    for (auto id : ids)
      storage += std::to_string(id) + "\n";
    out->tag = MLG_EXT_STRING;
    out->as.string = {storage.data(), static_cast<uint32_t>(storage.size())};
    return true;
  } catch (const std::exception &e) {
    return fail(error, e.what());
  }
}
bool piece(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
           MLGExtError *error) {
  try {
    if (count != 2 || args[0].tag != MLG_EXT_I64 || args[1].tag != MLG_EXT_I64)
      throw std::invalid_argument("tokenizer piece arguments");
    auto &map = get(args[0].as.i64).pieces;
    auto found = map.find(args[1].as.i64);
    if (found == map.end())
      throw std::invalid_argument("token id out of vocabulary");
    storage = found->second;
    out->tag = MLG_EXT_STRING;
    out->as.string = {storage.data(), static_cast<uint32_t>(storage.size())};
    return true;
  } catch (const std::exception &e) {
    return fail(error, e.what());
  }
}
bool close(const MLGExtValue *args, uint32_t count, MLGExtValue *out,
           MLGExtError *error) {
  if (count != 1 || args[0].tag != MLG_EXT_I64)
    return fail(error, "tokenizer close arguments");
  if (!tokenizers.erase(args[0].as.i64))
    return fail(error, "unknown tokenizer handle");
  out->tag = MLG_EXT_UNIT;
  return true;
}
const MLGExtValueTag string_arg[] = {MLG_EXT_STRING}, int_arg[] = {MLG_EXT_I64},
                     int_string[] = {MLG_EXT_I64, MLG_EXT_STRING},
                     two_int[] = {MLG_EXT_I64, MLG_EXT_I64};
const MLGExtFunctionDecl functions[] = {
    {"open", 1, MLG_EXT_I64, string_arg, open,
     "Open prepared byte-level BPE table."},
    {"_encode", 2, MLG_EXT_STRING, int_string, encode,
     "Encode with Unicode regex splitting and BPE."},
    {"piece", 2, MLG_EXT_STRING, two_int, piece,
     "Decode one token to raw bytes."},
    {"close", 1, MLG_EXT_UNIT, int_arg, close, "Release tokenizer."}};
const MLGExtModule module{MLG_EXT_ABI_VERSION, "std.tokenizer", functions, 4};
} // namespace
extern "C" const MLGExtModule *mulang_ext_init_v1() { return &module; }
