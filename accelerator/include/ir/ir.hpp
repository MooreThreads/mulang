#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mulang::accel::ir {

class Block;
class IRContext;
class Module;
class Operation;
class Region;
class Use;
class ValueImpl;

std::string_view comparison_symbol(std::string_view predicate);

struct Location {
  std::string file;
  std::size_t line = 1;
  std::size_t column = 1;

  static Location unknown();
};

enum class TypeKind {
  Unknown,
  Index,
  Bool,
  Integer,
  Float,
  Custom,
};

class Type {
public:
  Type() = default;

  static Type unknown();
  static Type index();
  static Type boolean();
  static Type i32();
  static Type i64();
  static Type f32();
  static Type custom(std::string spelling);
  static Type from_spelling(std::string_view spelling);

  TypeKind kind() const noexcept { return kind_; }
  const std::string &spelling() const noexcept { return spelling_; }
  bool valid() const noexcept { return kind_ != TypeKind::Unknown; }

  friend bool operator==(const Type &lhs, const Type &rhs) {
    return lhs.kind_ == rhs.kind_ && lhs.spelling_ == rhs.spelling_;
  }

  friend bool operator!=(const Type &lhs, const Type &rhs) {
    return !(lhs == rhs);
  }

private:
  Type(TypeKind kind, std::string spelling)
      : kind_(kind), spelling_(std::move(spelling)) {}

  TypeKind kind_ = TypeKind::Unknown;
  std::string spelling_;
};

class Attribute {
public:
  Attribute() = default;
  explicit Attribute(std::string spelling) : spelling_(std::move(spelling)) {}

  const std::string &spelling() const noexcept { return spelling_; }
  bool empty() const noexcept { return spelling_.empty(); }

private:
  std::string spelling_;
};

class IRContext {
public:
  IRContext() = default;

  std::uint64_t next_value_id() noexcept { return next_value_id_++; }

private:
  std::uint64_t next_value_id_ = 0;
};

class ValueImpl {
public:
  ValueImpl(IRContext *context, Type type, std::string name,
            Operation *operation, Block *block, std::size_t index);

  IRContext *context_ = nullptr;
  Type type_;
  std::string name_;
  Operation *owner_operation_ = nullptr;
  Block *owner_block_ = nullptr;
  std::size_t index_ = 0;
  std::uint64_t id_ = 0;
  std::vector<Use *> uses_;
};

class Value {
public:
  Value() = default;

  explicit operator bool() const noexcept { return impl_ != nullptr; }
  bool valid() const noexcept { return impl_ != nullptr; }
  ValueImpl *impl() const noexcept { return impl_; }

  Type type() const;
  const std::string &name() const;
  std::uint64_t id() const;
  Operation *defining_operation() const;
  Block *defining_block() const;
  std::size_t use_count() const;
  const std::vector<Use *> &uses() const;

  void set_name(std::string name);
  void replace_all_uses_with(Value replacement) const;

  friend bool operator==(Value lhs, Value rhs) {
    return lhs.impl_ == rhs.impl_;
  }

  friend bool operator!=(Value lhs, Value rhs) { return !(lhs == rhs); }

private:
  explicit Value(ValueImpl *impl) : impl_(impl) {}

  ValueImpl *impl_ = nullptr;

  friend class Operation;
  friend class Block;
  friend class Use;
  friend class ValueImpl;
};

class Use {
public:
  Use(Operation *user, std::size_t operand_index, Value value);

  Operation *user() const noexcept { return user_; }
  std::size_t operand_index() const noexcept { return operand_index_; }
  Value value() const noexcept { return value_; }

  void set(Value value);

private:
  Operation *user_ = nullptr;
  std::size_t operand_index_ = 0;
  Value value_;

  friend class Operation;
  friend class Value;
};

class Region {
public:
  Region(IRContext *context, Operation *parent);

  IRContext &context() const noexcept { return *context_; }
  Operation *parent_operation() const noexcept { return parent_; }

  Block &add_block();
  std::size_t block_count() const noexcept { return blocks_.size(); }
  Block &block(std::size_t index) const;
  const std::vector<std::unique_ptr<Block>> &blocks() const noexcept {
    return blocks_;
  }
  std::vector<std::unique_ptr<Block>> &blocks() noexcept { return blocks_; }

private:
  IRContext *context_ = nullptr;
  Operation *parent_ = nullptr;
  std::vector<std::unique_ptr<Block>> blocks_;
};

class Operation {
public:
  Operation(IRContext *context, std::string name, Location location,
            Block *parent);
  ~Operation();

  IRContext &context() const noexcept { return *context_; }
  const std::string &name() const noexcept { return name_; }
  const Location &location() const noexcept { return location_; }
  Block *parent_block() const noexcept { return parent_; }

  void set_symbol_name(std::string symbol);
  const std::string &symbol_name() const noexcept { return symbol_name_; }

  Value add_result(Type type, std::string name = {});
  std::size_t result_count() const noexcept { return results_.size(); }
  Value result(std::size_t index) const;
  const std::vector<std::unique_ptr<ValueImpl>> &results() const noexcept {
    return results_;
  }

  void add_operand(Value value);
  std::size_t operand_count() const noexcept { return operands_.size(); }
  Value operand(std::size_t index) const;
  const std::vector<std::unique_ptr<Use>> &operands() const noexcept {
    return operands_;
  }

  void add_generic_argument(std::string spelling);
  const std::vector<std::string> &generic_arguments() const noexcept {
    return generic_arguments_;
  }

  void add_attribute(std::string name, std::string value);
  const std::vector<std::pair<std::string, std::string>> &attributes() const noexcept {
    return attributes_;
  }
  const std::string *attribute(std::string_view name) const noexcept;
  void set_type_annotation(Type type);
  bool has_type_annotation() const noexcept { return type_annotation_.valid(); }
  const Type &type_annotation() const noexcept { return type_annotation_; }

  Region &add_region();
  std::size_t region_count() const noexcept { return regions_.size(); }
  Region &region(std::size_t index) const;
  const std::vector<std::unique_ptr<Region>> &regions() const noexcept {
    return regions_;
  }

  void drop_all_operands();

private:
  IRContext *context_ = nullptr;
  std::string name_;
  std::string symbol_name_;
  Location location_;
  Block *parent_ = nullptr;
  std::vector<std::unique_ptr<ValueImpl>> results_;
  std::vector<std::unique_ptr<Use>> operands_;
  std::vector<std::string> generic_arguments_;
  std::vector<std::pair<std::string, std::string>> attributes_;
  Type type_annotation_;
  std::vector<std::unique_ptr<Region>> regions_;

  friend class Block;
  friend class Module;
};

class Block {
public:
  Block(IRContext *context, Region *parent);
  ~Block();

  IRContext &context() const noexcept { return *context_; }
  Region *parent_region() const noexcept { return parent_; }

  Operation &create_operation(std::string name,
                              const std::vector<Value> &operands = {},
                              const std::vector<Type> &result_types = {},
                              Location location = Location::unknown(),
                              std::string symbol = {});

  void append(std::unique_ptr<Operation> operation);
  bool erase(Operation &operation);

  std::size_t operation_count() const noexcept { return operations_.size(); }
  Operation &operation(std::size_t index) const;
  const std::vector<std::unique_ptr<Operation>> &operations() const noexcept {
    return operations_;
  }
  std::vector<std::unique_ptr<Operation>> &operations() noexcept {
    return operations_;
  }

  Value add_argument(Type type, std::string name = {});
  std::size_t argument_count() const noexcept { return arguments_.size(); }
  Value argument(std::size_t index) const;
  const std::vector<std::unique_ptr<ValueImpl>> &arguments() const noexcept {
    return arguments_;
  }

private:
  IRContext *context_ = nullptr;
  Region *parent_ = nullptr;
  std::vector<std::unique_ptr<ValueImpl>> arguments_;
  std::vector<std::unique_ptr<Operation>> operations_;
};

class Module {
public:
  explicit Module(IRContext &context);

  IRContext &context() const noexcept { return context_; }
  Region &body() noexcept { return body_; }
  const Region &body() const noexcept { return body_; }
  Block &entry_block() noexcept;
  const Block &entry_block() const noexcept;

  bool register_symbol(Operation &operation);
  Operation *lookup_symbol(std::string_view name) const;

private:
  IRContext &context_;
  Region body_;
  std::map<std::string, Operation *> symbols_;
};

class IRBuilder {
public:
  explicit IRBuilder(Block &block) : block_(block) {}

  Operation &create(std::string name, const std::vector<Value> &operands = {},
                    const std::vector<Type> &result_types = {},
                    Location location = Location::unknown(),
                    std::string symbol = {}) {
    return block_.create_operation(std::move(name), operands, result_types,
                                   std::move(location), std::move(symbol));
  }

  Block &block() noexcept { return block_; }

private:
  Block &block_;
};

} // namespace mulang::accel::ir
