//
//  client.h
//  YCSB-C
//
//  Created by Jinglei Ren on 12/10/14.
//  Copyright (c) 2014 Jinglei Ren <jinglei@ren.systems>.
//

#ifndef YCSB_C_CLIENT_H_
#define YCSB_C_CLIENT_H_

#include <string>
#include "db.h"
#include "core_workload.h"
#include "utils.h"

namespace ycsbc {

class Client {
 public:
  Client(DB &db, CoreWorkload &wl) : db_(db), workload_(wl) {
    workload_.InitKeyBuffer(key);
    workload_.InitPairs(pairs);
    workload_.InitKeyBuffer(txn_key);
    read_fields.reserve(1);
    read_fields.emplace_back();
  }
  
  virtual bool DoInsert();
  virtual bool DoTransaction();
  
  virtual ~Client() { }
  
 protected:
  
  virtual int TransactionRead();
  virtual int TransactionReadModifyWrite();
  virtual int TransactionScan();
  virtual int TransactionUpdate();
  virtual int TransactionInsert();
  
  DB &db_;
  CoreWorkload &workload_;
  std::string key;
  std::string txn_key;
  std::vector<DB::KVPair> pairs;
  std::vector<DB::KVPair> read_result;
  std::vector<std::vector<DB::KVPair>> scan_result;
  std::vector<std::string> read_fields;
};

inline bool Client::DoInsert() {
  workload_.NextSequenceKey(key);
  workload_.UpdateValues(pairs);
  return (db_.Insert(workload_.NextTable(), key, pairs) == DB::kOK);
}

inline bool Client::DoTransaction() {
  int status = -1;
  switch (workload_.NextOperation()) {
    case READ:
      status = TransactionRead();
      break;
    case UPDATE:
      status = TransactionUpdate();
      break;
    case INSERT:
      status = TransactionInsert();
      break;
    case SCAN:
      status = TransactionScan();
      break;
    case READMODIFYWRITE:
      status = TransactionReadModifyWrite();
      break;
    default:
      throw utils::Exception("Operation request is not recognized!");
  }
  assert(status >= 0);
  return (status == DB::kOK);
}

inline int Client::TransactionRead() {
  const std::string &table = workload_.NextTable();
  workload_.NextTransactionKey(txn_key);
  read_result.clear();
  if (!workload_.read_all_fields()) {
    workload_.NextFieldName(read_fields[0]);
    return db_.Read(table, txn_key, &read_fields, read_result);
  } else {
    return db_.Read(table, txn_key, NULL, read_result);
  }
}

inline int Client::TransactionReadModifyWrite() {
  const std::string &table = workload_.NextTable();
  workload_.NextTransactionKey(txn_key);
  read_result.clear();

  if (!workload_.read_all_fields()) {
    workload_.NextFieldName(read_fields[0]);
    db_.Read(table, txn_key, &read_fields, read_result);
  } else {
    db_.Read(table, txn_key, NULL, read_result);
  }

  if (workload_.write_all_fields()) {
    workload_.BuildValues(pairs);
  } else {
    pairs.clear();
    workload_.BuildUpdate(pairs);
  }
  return db_.Update(table, txn_key, pairs);
}

inline int Client::TransactionScan() {
  const std::string &table = workload_.NextTable();
  workload_.NextTransactionKey(txn_key);
  int len = workload_.NextScanLength();
  scan_result.clear();
  if (!workload_.read_all_fields()) {
    workload_.NextFieldName(read_fields[0]);
    return db_.Scan(table, txn_key, len, &read_fields, scan_result);
  } else {
    return db_.Scan(table, txn_key, len, NULL, scan_result);
  }
}

inline int Client::TransactionUpdate() {
  const std::string &table = workload_.NextTable();
  workload_.NextTransactionKey(txn_key);
  if (workload_.write_all_fields()) {
    workload_.BuildValues(pairs);
  } else {
    pairs.clear();
    workload_.BuildUpdate(pairs);
  }
  return db_.Update(table, txn_key, pairs);
}

inline int Client::TransactionInsert() {
  const std::string &table = workload_.NextTable();
  workload_.NextSequenceKey(key);
  workload_.BuildValues(pairs);
  return db_.Insert(table, key, pairs);
} 

} // ycsbc

#endif // YCSB_C_CLIENT_H_
