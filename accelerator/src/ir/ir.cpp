#include "ir/ir.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace mulang::accel::ir {

namespace {

const std::string &empty_string() {
  static const std::string empty;
  return empty;
}

} // namespace

Location Location::unknown() { return {}; }

Type Type::unknown() { return Type(TypeKind::Unknown, "unknown"); }
Type Type::index() { return Type(TypeKind::Index, "index"); }
Type Type::boolean() { return Type(TypeKind::Bool, "bool"); }

std::string_view comparison_symbol(std::string_view predicate) {
  if (predicate == "lt") return "<";
  if (predicate == "le") return "<=";
  if (predicate == "gt") return ">";
  if (predicate == "ge") return ">=";
  if (predicate == "eq") return "==";
  if (predicate == "ne") return "!=";
  return {};
}
Type Type::i32() { return Type(TypeKind::Integer, "i32"); }
Type Type::i64() { return Type(TypeKind::Integer, "i64"); }
Type Type::f32() { return Type(TypeKind::Float, "f32"); }

Type Type::custom(std::string spelling) {
  if (spelling.empty())
    return Type::unknown();
  return Type(TypeKind::Custom, std::move(spelling));
}

Type Type::from_spelling(std::string_view spelling) {
  if (spelling == "index")
    return index();
  if (spelling == "bool")
    return boolean();
  if (spelling == "i32")
    return i32();
  if (spelling == "i64")
    return i64();
  if (spelling == "f32")
    return f32();
  if (spelling.empty() || spelling == "unknown")
    return unknown();
  return custom(std::string(spelling));
}

ValueImpl::ValueImpl(IRContext *context, Type type, std::string name,
                     Operation *operation, Block *block, std::size_t index)
    : context_(context), type_(std::move(type)), name_(std::move(name)),
      owner_operation_(operation), owner_block_(block), index_(index),
      id_(context->next_value_id()) {}

Type Value::type() const {
  return impl_ == nullptr ? Type::unknown() : impl_->type_;
}

const std::string &Value::name() const {
  return impl_ == nullptr ? empty_string() : impl_->name_;
}

std::uint64_t Value::id() const { return impl_ == nullptr ? 0 : impl_->id_; }

Operation *Value::defining_operation() const {
  return impl_ == nullptr ? nullptr : impl_->owner_operation_;
}

Block *Value::defining_block() const {
  return impl_ == nullptr ? nullptr : impl_->owner_block_;
}

std::size_t Value::use_count() const {
  return impl_ == nullptr ? 0 : impl_->uses_.size();
}

const std::vector<Use *> &Value::uses() const {
  static const std::vector<Use *> empty;
  return impl_ == nullptr ? empty : impl_->uses_;
}

void Value::set_name(std::string name) {
  if (impl_ != nullptr)
    impl_->name_ = std::move(name);
}

void Value::replace_all_uses_with(Value replacement) const {
  if (impl_ == nullptr || impl_ == replacement.impl_)
    return;
  const auto uses = impl_->uses_;
  for (Use *use : uses)
    use->set(replacement);
}

void Use::set(Value value) {
  if (value_ == value)
    return;
  if (value_.impl_ != nullptr) {
    auto &uses = value_.impl_->uses_;
    uses.erase(std::remove(uses.begin(), uses.end(), this), uses.end());
  }
  value_ = value;
  if (value_.impl_ != nullptr)
    value_.impl_->uses_.push_back(this);
}

Use::Use(Operation *user, std::size_t operand_index, Value value)
    : user_(user), operand_index_(operand_index), value_() {
  set(value);
}

Operation::Operation(IRContext *context, std::string name, Location location,
                     Block *parent)
    : context_(context), name_(std::move(name)), location_(std::move(location)),
      parent_(parent) {}

Operation::~Operation() { drop_all_operands(); }

void Operation::set_symbol_name(std::string symbol) {
  symbol_name_ = std::move(symbol);
}

Value Operation::add_result(Type type, std::string name) {
  const std::size_t index = results_.size();
  auto result = std::make_unique<ValueImpl>(
      context_, std::move(type), std::move(name), this, parent_, index);
  Value value(result.get());
  results_.push_back(std::move(result));
  return value;
}

Value Operation::result(std::size_t index) const {
  if (index >= results_.size())
    throw std::out_of_range("result index");
  return Value(results_[index].get());
}

void Operation::add_operand(Value value) {
  const std::size_t index = operands_.size();
  operands_.push_back(std::make_unique<Use>(this, index, value));
}

Value Operation::operand(std::size_t index) const {
  if (index >= operands_.size())
    throw std::out_of_range("operand index");
  return operands_[index]->value();
}

void Operation::add_generic_argument(std::string spelling) {
  generic_arguments_.push_back(std::move(spelling));
}

void Operation::add_attribute(std::string name, std::string value) {
  for (auto &attribute : attributes_) {
    if (attribute.first == name) {
      attribute.second = std::move(value);
      return;
    }
  }
  attributes_.emplace_back(std::move(name), std::move(value));
}

const std::string *Operation::attribute(std::string_view name) const noexcept {
  for (const auto &attribute : attributes_)
    if (attribute.first == name)
      return &attribute.second;
  return nullptr;
}

void Operation::set_type_annotation(Type type) {
  type_annotation_ = std::move(type);
}

Region &Operation::add_region() {
  regions_.push_back(std::make_unique<Region>(context_, this));
  return *regions_.back();
}

Region &Operation::region(std::size_t index) const {
  if (index >= regions_.size())
    throw std::out_of_range("region index");
  return *regions_[index];
}

void Operation::drop_all_operands() {
  for (auto &operand : operands_)
    operand->set(Value());
  operands_.clear();
}

Block::Block(IRContext *context, Region *parent)
    : context_(context), parent_(parent) {}

Block::~Block() {
  for (auto &operation : operations_)
    operation->drop_all_operands();
}

Operation &Block::create_operation(std::string name,
                                   const std::vector<Value> &operands,
                                   const std::vector<Type> &result_types,
                                   Location location, std::string symbol) {
  auto operation = std::make_unique<Operation>(context_, std::move(name),
                                               std::move(location), this);
  operation->set_symbol_name(std::move(symbol));
  for (Value operand : operands)
    operation->add_operand(operand);
  for (const Type &type : result_types)
    operation->add_result(type);
  Operation &reference = *operation;
  operations_.push_back(std::move(operation));
  return reference;
}

void Block::append(std::unique_ptr<Operation> operation) {
  if (operation == nullptr)
    throw std::invalid_argument("null operation");
  operation->parent_ = this;
  operations_.push_back(std::move(operation));
}

bool Block::erase(Operation &operation) {
  const auto it =
      std::find_if(operations_.begin(), operations_.end(),
                   [&](const std::unique_ptr<Operation> &candidate) {
                     return candidate.get() == &operation;
                   });
  if (it == operations_.end())
    return false;
  for (const auto &result : operation.results_) {
    if (!result->uses_.empty())
      return false;
  }
  operation.drop_all_operands();
  operations_.erase(it);
  return true;
}

Operation &Block::operation(std::size_t index) const {
  if (index >= operations_.size())
    throw std::out_of_range("operation index");
  return *operations_[index];
}

Value Block::add_argument(Type type, std::string name) {
  const std::size_t index = arguments_.size();
  auto argument = std::make_unique<ValueImpl>(
      context_, std::move(type), std::move(name), nullptr, this, index);
  Value value(argument.get());
  arguments_.push_back(std::move(argument));
  return value;
}

Value Block::argument(std::size_t index) const {
  if (index >= arguments_.size())
    throw std::out_of_range("argument index");
  return Value(arguments_[index].get());
}

Region::Region(IRContext *context, Operation *parent)
    : context_(context), parent_(parent) {}

Block &Region::add_block() {
  blocks_.push_back(std::make_unique<Block>(context_, this));
  return *blocks_.back();
}

Block &Region::block(std::size_t index) const {
  if (index >= blocks_.size())
    throw std::out_of_range("block index");
  return *blocks_[index];
}

Module::Module(IRContext &context)
    : context_(context), body_(&context, nullptr) {
  body_.add_block();
}

Block &Module::entry_block() noexcept { return body_.block(0); }

const Block &Module::entry_block() const noexcept { return body_.block(0); }

bool Module::register_symbol(Operation &operation) {
  if (operation.symbol_name().empty())
    return true;
  return symbols_.emplace(operation.symbol_name(), &operation).second;
}

Operation *Module::lookup_symbol(std::string_view name) const {
  const auto it = symbols_.find(std::string(name));
  return it == symbols_.end() ? nullptr : it->second;
}

} // namespace mulang::accel::ir
