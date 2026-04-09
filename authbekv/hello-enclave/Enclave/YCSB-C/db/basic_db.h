//
//  basic_db.h
//  YCSB-C
//
//  Created by Jinglei Ren on 12/17/14.
//  Copyright (c) 2014 Jinglei Ren <jinglei@ren.systems>.
//

#ifndef YCSB_C_BASIC_DB_H_
#define YCSB_C_BASIC_DB_H_

#include "core/db.h"

#include <iostream>
#include <string>
#include <mutex>
#include "core/properties.h"

extern "C" int sgx_printf(const char *fmt, ...);

namespace ycsbc {

class BasicDB : public DB {
 public:
  BasicDB(utils::Properties &props) {
    verbose = props.GetIntProperty("basicdb.verbose");
  }

  void Init() {
    if (verbose) {
      std::lock_guard<std::mutex> lock(mutex_);
    }
  }

  int Read(const std::string &table, const std::string &key,
           const std::vector<std::string> *fields,
           std::vector<KVPair> &result) {
    if (verbose) {
      std::lock_guard<std::mutex> lock(mutex_);
    }
    return 0;
  }

  int Scan(const std::string &table, const std::string &key,
           int len, const std::vector<std::string> *fields,
           std::vector<std::vector<KVPair>> &result) {
    if (verbose) {
      std::lock_guard<std::mutex> lock(mutex_);
    }
    return 0;
  }

  int Update(const std::string &table, const std::string &key,
             std::vector<KVPair> &values) {
    if (verbose) {
      std::lock_guard<std::mutex> lock(mutex_);
    }
    return 0;
  }

  int Insert(const std::string &table, const std::string &key,
             std::vector<KVPair> &values) {
    if (verbose) {
      std::lock_guard<std::mutex> lock(mutex_);
    }
    sgx_printf("key=%s\n", key.c_str());
    return 0;
  }

  int Delete(const std::string &table, const std::string &key) {
    if (verbose) {
      std::lock_guard<std::mutex> lock(mutex_);
    }
    return 0; 
  }

 private:
  bool verbose;
  std::mutex mutex_;
};

} // ycsbc

#endif // YCSB_C_BASIC_DB_H_

