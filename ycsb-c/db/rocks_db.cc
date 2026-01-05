//
//  rocks_db.cc
//  YCSB-C
//
//  Created by Rob Johnson on 3/20/2022.
//  Copyright (c) 2022 VMware.
//

#include "db/rocks_db.h"
#include <cstdlib>
#include <cstdint>
#include <string>
#include <vector>
#include <rocksdb/cache.h>
#include <rocksdb/convenience.h>
#include <rocksdb/table.h>
#include <rocksdb/utilities/options_util.h>

using std::string;
using std::vector;

namespace ycsbc {

void RocksDB::InitializeOptions(utils::Properties &props)
{
  const std::map<std::string, std::string> &m = (const std::map<std::string, std::string> &)props;
  rocksdb::ConfigOptions copts;

  if (m.count("rocksdb.config_file")) {
    std::vector<rocksdb::ColumnFamilyDescriptor> cf_descs;
    assert(LoadOptionsFromFile(copts, m.at("rocksdb.config_file"), &options, &cf_descs) == rocksdb::Status::OK());
  }

  std::unordered_map<std::string, std::string> options_map;
  for (auto tuple : m) {
    if (tuple.first.find("rocksdb.options.") == 0) {
      auto key = tuple.first.substr(strlen("rocksdb.options."), std::string::npos);
      options_map[key] = tuple.second;

    } else if (tuple.first == "rocksdb.write_options.sync") {
      long int sync = props.GetIntProperty("rocksdb.write_options.sync");
      woptions.sync = sync;
    } else if (tuple.first == "rocksdb.write_options.disableWAL") {
      long int disableWAL = props.GetIntProperty("rocksdb.write_options.disableWAL");
      woptions.disableWAL = disableWAL;
    } else if (tuple.first == "rocksdb.config_file") {
      // ignore it here -- loaded above
    } else if (tuple.first == "rocksdb.database_filename") {
      // ignore it, used in constructor
    } else if (tuple.first.find("rocksdb.") == 0) {
      std::cout << "Unknown rocksdb config option " << tuple.first << std::endl;
      assert(0);
    }
  }
  rocksdb::Options new_options;
  assert(GetDBOptionsFromMap(copts, options, options_map, &new_options) == rocksdb::Status::OK());
  options = new_options;
  // Configure block cache (default 2GB unless overridden via properties).
  uint64_t block_cache_size_bytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
  const std::string block_cache_size_override =
      props.GetProperty("rocksdb.block_cache_size_bytes");
  if (!block_cache_size_override.empty()) {
    char *end = nullptr;
    const unsigned long long parsed = std::strtoull(block_cache_size_override.c_str(), &end, 10);
    if (end != block_cache_size_override.c_str() && *end == '\0') {
      block_cache_size_bytes = static_cast<uint64_t>(parsed);
    } else {
      std::cout << "Invalid rocksdb.block_cache_size_bytes=" << block_cache_size_override
                << ", using default " << block_cache_size_bytes << std::endl;
    }
  }
  rocksdb::BlockBasedTableOptions table_options;
  if (options.table_factory) {
    const auto *existing = options.table_factory->GetOptions<rocksdb::BlockBasedTableOptions>();
    if (existing != nullptr) {
      table_options = *existing;
    }
  }
  table_options.block_cache = rocksdb::NewLRUCache(block_cache_size_bytes);
  options.table_factory.reset(rocksdb::NewBlockBasedTableFactory(table_options));
}

  RocksDB::RocksDB(utils::Properties &props, bool preloaded)
{
  InitializeOptions(props);
  std::string database_filename = props.GetProperty("rocksdb.database_filename");
  options.create_if_missing = !preloaded;
  options.error_if_exists = !preloaded;
  rocksdb::Status status = rocksdb::DB::Open(options, database_filename, &db);
  assert(status.ok());
}

RocksDB::~RocksDB()
{
  delete db;
}

void RocksDB::Init()
{
  uint64_t cap = 0;
  uint64_t usage = 0;
  if (db->GetIntProperty("rocksdb.block-cache-capacity", &cap) &&
      db->GetIntProperty("rocksdb.block-cache-usage", &usage)) {
    std::cout << "Block cache capacity: " << cap
              << " bytes, current usage: " << usage << " bytes" << std::endl;
  }
}

void RocksDB::Close()
{
}

int RocksDB::Read(const string &table,
                     const string &key,
                     const vector<string> *fields,
                     vector<KVPair> &result)
{
  string value;
  rocksdb::Status status = db->Get(roptions, rocksdb::Slice(key), &value);
  assert(status.ok() || status.IsNotFound()); // TODO is it expected we're querying non-existing keys?
  return DB::kOK;
}

int RocksDB::Scan(const string &table,
                  const string &key, int len,
                  const vector<string> *fields,
                  vector<vector<KVPair>> &result)
{
  rocksdb::Iterator* it = db->NewIterator(roptions);
  int i = 0;
  for (it->Seek(key); i < len && it->Valid(); it->Next()) {
    i++;
  }
  delete it;
  return DB::kOK;
}

int RocksDB::Update(const string &table,
                    const string &key,
                    vector<KVPair> &values)
{
  return Insert(table, key, values);
}

int RocksDB::Insert(const string &table, const string &key, vector<KVPair> &values)
{
  assert(values.size() == 1);
  rocksdb::Status status = db->Put(woptions, rocksdb::Slice(key), rocksdb::Slice(values[0].second));
  assert(status.ok());
  return DB::kOK;
}

int RocksDB::Delete(const string &table, const string &key)
{
  rocksdb::Status status = db->Delete(woptions, rocksdb::Slice(key));
  assert(status.ok());
  return DB::kOK;
}

} // ycsbc


// Might want this for later:
//
//
//     inline void sync(bool /*fullSync*/) {
//         static struct rocksdb::FlushOptions foptions = rocksdb::FlushOptions();
//         rocksdb::Status status = db.Flush(foptions);
//         assert(status.ok());
//     }
