#pragma once

#include <string>
#include <vector>

namespace mulang_vm {

struct StringTable {
  std::vector<std::string> keys;
  std::vector<std::string> values;

  int count() const { return static_cast<int>(keys.size()); }
  std::string get(const std::string& key) const {
    for (std::size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == key) return values[i];
    return "";
  }
  void put(const std::string& key, const std::string& value) {
    for (std::size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == key) {
        values[i] = value;
        return;
      }
    keys.push_back(key);
    values.push_back(value);
  }
  void first(const std::string& key, const std::string& value) {
    if (get(key).empty()) put(key, value);
  }
};

struct ModuleInterface {
  std::string name;
  StringTable exprs;
  StringTable types;
  StringTable ctors;
  StringTable expr_exports;
  StringTable type_exports;
  StringTable ctor_exports;
  std::vector<std::string> subscriptables;
  std::vector<std::string> exported_subscriptables;
};

}  // namespace mulang_vm
