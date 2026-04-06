//
//  properties.h
//  YCSB-C
//
//  Created by Jinglei Ren on 12/9/14.
//  Copyright (c) 2014 Jinglei Ren <jinglei@ren.systems>.
//

#ifndef YCSB_C_PROPERTIES_H_
#define YCSB_C_PROPERTIES_H_

#include <string>
#include <map>
#include <fstream>
#include <cassert>
#include "utils.h"

extern "C" int sgx_printf(const char *fmt, ...);

namespace utils {

class Properties {
 public:
  const std::string &GetProperty(const std::string &key,
      const std::string &default_value = std::string()) const;
  const std::string &operator[](const std::string &key) const;

  long int GetIntProperty(const std::string &key) const;
  //int operator[](const std::string &key) const;

  const std::map<std::string, std::string> &properties() const;

  void SetProperty(const std::string &key, const std::string &value);
  bool Load(std::string type);
 private:
  std::map<std::string, std::string> properties_;
};

inline const std::string &Properties::GetProperty(const std::string &key,
    const std::string &default_value) const {
  std::map<std::string, std::string>::const_iterator it = properties_.find(key);
  if (properties_.end() == it) {
    return default_value;
  } else return it->second;
}

inline const std::string &Properties::operator[](const std::string &key) const {
  return properties_.at(key);
}

inline long int Properties::GetIntProperty(const std::string &key) const {
  std::string s = GetProperty(key);
  return stol(s);
}

// inline int Properties::operator[](const std::string &key) const {
//   return GetProperty(key);
// }

inline const std::map<std::string, std::string> &Properties::properties() const {
  return properties_;
}

inline void Properties::SetProperty(const std::string &key,
                                    const std::string &value) {
  properties_[key] = value;
}

inline bool Properties::Load(std::string type) {
  properties_["workload"] = "com.yahoo.ycsb.workloads.CoreWorkload";

  if (type == "load.spec") {
    properties_["recordcount"] = "10";
    properties_["fieldcount"] = "1";
  } else if (type == "workloadf.spec") {
    properties_["operationcount"] = "100000";
    properties_["readallfields"] = "true";
    properties_["readproportion"] = "0.5";
    properties_["updateproportion"] = "0";
    properties_["scanproportion"] = "0";
    properties_["insertproportion"] = "0";
    properties_["readmodifywriteproportion"] = "0.5";
    properties_["requestdistribution"] = "zipfian";
  } else if (type == "workloada.spec") {
    properties_["recordcount"] = "10";
    properties_["fieldcount"] = "1";
    properties_["readallfields"] = "true";
    properties_["requestdistribution"] = "zipfian";
    properties_["readproportion"] = "0.5";
    properties_["updateproportion"] = "0.5";
    properties_["scanproportion"] = "0";
    properties_["insertproportion"] = "0";
  } else if (type == "workloadb.spec") {
    properties_["operationcount"] = "100000";
    properties_["readallfields"] = "true";
    properties_["readproportion"] = "0.95";
    properties_["updateproportion"] = "0.05";
    properties_["scanproportion"] = "0";
    properties_["insertproportion"] = "0";
    properties_["requestdistribution"] = "zipfian";
  } else if (type == "workloadc.spec") {
    properties_["operationcount"] = "1000000";
    properties_["readallfields"] = "true";
    properties_["readproportion"] = "1";
    properties_["updateproportion"] = "0";
    properties_["scanproportion"] = "0";
    properties_["insertproportion"] = "0";
    properties_["requestdistribution"] = "zipfian";
  } else if (type == "workloadd.spec") {
    properties_["operationcount"] = "100000";
    properties_["readallfields"] = "true";
    properties_["readproportion"] = "0.95";
    properties_["updateproportion"] = "0";
    properties_["scanproportion"] = "0";
    properties_["insertproportion"] = "0.05";
    properties_["requestdistribution"] = "zipfian";
  } else if (type == "workloade.spec") {
    properties_["operationcount"] = "100000";
    properties_["readallfields"] = "true";
    properties_["readproportion"] = "0";
    properties_["updateproportion"] = "0";
    properties_["scanproportion"] = "0.95";
    properties_["insertproportion"] = "0.05";
    properties_["requestdistribution"] = "zipfian";
    properties_["maxscanlength"]= "100";
    properties_["scanlengthdistribution"] = "uniform";
  } else {
    sgx_printf("wrong workload type=%s\n", type);
    *((int*)0) = 0;
  }
  return true;
}

} // utils

#endif // YCSB_C_PROPERTIES_H_
