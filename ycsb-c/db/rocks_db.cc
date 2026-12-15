//
//  rocks_db.cc
//  YCSB-C
//
//  Created by Rob Johnson on 3/20/2022.
//  Copyright (c) 2022 VMware.
//

#include "db/rocks_db.h"
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <rocksdb/convenience.h>
#include <rocksdb/utilities/options_util.h>

using std::string;
using std::vector;

namespace ycsbc {
namespace {

constexpr const char kRocksDBOptionsPrefix[] = "rocksdb.options.";

// Apply each rocksdb.options.<name> property as a DB option or, failing that,
// as a column-family option (write_buffer_size, compression, ...).
rocksdb::Options ApplyInlineRocksDBOptions(const rocksdb::Options& base_options,
                                           const utils::Properties& props) {
  rocksdb::ConfigOptions config_options;
  config_options.ignore_unsupported_options = false;

  rocksdb::Options current_options = base_options;
  for (const auto& entry : props.properties()) {
    const auto& property_key = entry.first;
    const auto& property_value = entry.second;
    if (property_key.rfind(kRocksDBOptionsPrefix, 0) != 0) {
      continue;
    }

    const auto option_key = property_key.substr(strlen(kRocksDBOptionsPrefix));
    const std::unordered_map<std::string, std::string> option_map = {
        {option_key, property_value},
    };

    rocksdb::DBOptions db_options(current_options);
    const rocksdb::Status db_status = rocksdb::GetDBOptionsFromMap(
        config_options, db_options, option_map, &db_options);
    if (db_status.ok()) {
      current_options = rocksdb::Options(
          db_options,
          static_cast<const rocksdb::ColumnFamilyOptions&>(current_options));
      continue;
    }

    rocksdb::ColumnFamilyOptions cf_options(current_options);
    const rocksdb::Status cf_status = rocksdb::GetColumnFamilyOptionsFromMap(
        config_options, cf_options, option_map, &cf_options);
    if (cf_status.ok()) {
      current_options = rocksdb::Options(
          static_cast<const rocksdb::DBOptions&>(current_options), cf_options);
      continue;
    }

    throw utils::Exception(
        "Invalid RocksDB option '" + property_key + "=" + property_value +
        "' (DB parser: " + db_status.ToString() +
        ", CF parser: " + cf_status.ToString() + ")");
  }

  return current_options;
}

}  // namespace

void RocksDB::InitializeOptions(utils::Properties &props)
{
  const auto& properties = props.properties();
  rocksdb::ConfigOptions copts;

  if (properties.count("rocksdb.config_file")) {
    std::vector<rocksdb::ColumnFamilyDescriptor> cf_descs;
    assert(LoadOptionsFromFile(copts, properties.at("rocksdb.config_file"),
                               &options, &cf_descs) == rocksdb::Status::OK());
  }

  for (const auto& tuple : properties) {
    if (tuple.first == "rocksdb.write_options.sync") {
      long int sync = props.GetIntProperty("rocksdb.write_options.sync");
      woptions.sync = sync;
    } else if (tuple.first == "rocksdb.write_options.disableWAL") {
      long int disableWAL = props.GetIntProperty("rocksdb.write_options.disableWAL");
      woptions.disableWAL = disableWAL;
    } else if (tuple.first == "rocksdb.config_file") {
      // ignore it here -- loaded above
    } else if (tuple.first == "rocksdb.database_filename") {
      // ignore it, used in constructor
    } else if (tuple.first.rfind(kRocksDBOptionsPrefix, 0) == 0) {
      // Parsed below by ApplyInlineRocksDBOptions().
    } else if (tuple.first.find("rocksdb.") == 0) {
      std::cout << "Unknown rocksdb config option " << tuple.first << std::endl;
      assert(0);
    }
  }
  options = ApplyInlineRocksDBOptions(options, props);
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
}

void RocksDB::Close()
{
}

int RocksDB::Read(const string &table,
                     const string &key,
                     const vector<string> *fields,
                     vector<KVPair> &result)
{
  (void)table;
  (void)fields;
  (void)result;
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
  (void)table;
  (void)fields;
  (void)result;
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
  (void)table;
  assert(values.size() == 1);
  rocksdb::Status status = db->Put(woptions, rocksdb::Slice(key), rocksdb::Slice(values[0].second));
  assert(status.ok());
  return DB::kOK;
}

int RocksDB::Delete(const string &table, const string &key)
{
  (void)table;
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
