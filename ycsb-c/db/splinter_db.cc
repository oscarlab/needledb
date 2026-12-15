//
//  splinter_db.cc
//  YCSB-C
//
//  Created by Rob Johnson on 3/20/2022.
//  Copyright (c) 2022 VMware.
//

#include "db/splinter_db.h"
extern "C" {
#include "splinterdb/default_data_config.h"
void splinterdb_register_thread(splinterdb *kvs) __attribute__((weak));
void splinterdb_deregister_thread(splinterdb *kvs) __attribute__((weak));
int  platform_register_thread(void) __attribute__((weak));
void platform_deregister_thread(void) __attribute__((weak));
}

#include <cassert>
#include <string>
#include <vector>

using std::string;
using std::vector;

namespace {
thread_local bool platform_thread_registered{false};

// SplinterDB's main branch registers threads with the platform layer and
// needs it before splinterdb_create/open; NeedleDB's SplinterDB registers
// them with splinterdb_register_thread. Use whichever the library provides.
inline void maybe_register_thread(splinterdb *kvs) {
  if (kvs != nullptr && splinterdb_register_thread != nullptr) {
    splinterdb_register_thread(kvs);
    return;
  }
  if (platform_register_thread != nullptr && !platform_thread_registered) {
    const int rc = platform_register_thread();
    assert(rc == 0);
    platform_thread_registered = true;
  }
}

inline void maybe_deregister_thread(splinterdb *kvs) {
  if (kvs != nullptr && splinterdb_deregister_thread != nullptr) {
    splinterdb_deregister_thread(kvs);
    return;
  }
  if (platform_deregister_thread != nullptr && platform_thread_registered) {
    platform_deregister_thread();
    platform_thread_registered = false;
  }
}
}  // namespace

namespace ycsbc {

SplinterDB::SplinterDB(utils::Properties &props, bool preloaded) {
  uint64_t max_key_size = props.GetIntProperty("splinterdb.max_key_size");

  default_data_config_init(max_key_size, &data_cfg);
  splinterdb_cfg = {};
  splinterdb_cfg.filename                 = props.GetProperty("splinterdb.filename").c_str();
  splinterdb_cfg.cache_size               = props.GetIntProperty("splinterdb.cache_size_mb") * 1024 * 1024;
  splinterdb_cfg.disk_size                = props.GetIntProperty("splinterdb.disk_size_gb") * 1024 * 1024 * 1024;
  splinterdb_cfg.data_cfg                 = &data_cfg;
  splinterdb_cfg.heap_handle              = NULL;
  splinterdb_cfg.heap_id                  = NULL;
  splinterdb_cfg.page_size                = props.GetIntProperty("splinterdb.page_size");
  splinterdb_cfg.extent_size              = props.GetIntProperty("splinterdb.extent_size");
  splinterdb_cfg.io_flags                 = props.GetIntProperty("splinterdb.io_flags");
  splinterdb_cfg.io_perms                 = props.GetIntProperty("splinterdb.io_perms");
  splinterdb_cfg.io_async_queue_depth     = props.GetIntProperty("splinterdb.io_async_queue_depth");
  splinterdb_cfg.cache_use_stats          = props.GetIntProperty("splinterdb.cache_use_stats");
  splinterdb_cfg.cache_logfile            = props.GetProperty("splinterdb.cache_logfile").c_str();
  splinterdb_cfg.btree_rough_count_height = props.GetIntProperty("splinterdb.btree_rough_count_height");
#ifdef SPLINTERDB_MAX_KEY_SIZE
  splinterdb_cfg.filter_remainder_size    = props.GetIntProperty("splinterdb.filter_remainder_size");
  splinterdb_cfg.filter_index_size        = props.GetIntProperty("splinterdb.filter_index_size");
#else
  splinterdb_cfg.filter_hash_size         = props.GetIntProperty("splinterdb.filter_remainder_size");
  splinterdb_cfg.filter_log_index_size    = props.GetIntProperty("splinterdb.filter_index_size");
#endif
#ifdef SPLINTERDB_MAX_KEY_SIZE
  // Old API includes a use_filter switch in splinterdb_config.
  splinterdb_cfg.use_filter               = (props.GetIntProperty("splinterdb.use_filter") == 1);
#else
  // New API exposes task scheduling knobs in splinterdb_config.
  splinterdb_cfg.num_memtable_bg_threads  = props.GetIntProperty("splinterdb.num_memtable_bg_threads");
  splinterdb_cfg.num_normal_bg_threads    = props.GetIntProperty("splinterdb.num_normal_bg_threads");
  splinterdb_cfg.queue_scale_percent      = props.GetIntProperty("splinterdb.queue_scale_percent");
#endif
  splinterdb_cfg.use_log                  = props.GetIntProperty("splinterdb.use_log");
  splinterdb_cfg.memtable_capacity        = props.GetIntProperty("splinterdb.memtable_capacity");
  splinterdb_cfg.fanout                   = props.GetIntProperty("splinterdb.fanout");
#ifdef SPLINTERDB_MAX_KEY_SIZE
  splinterdb_cfg.max_branches_per_node    = props.GetIntProperty("splinterdb.max_branches_per_node");
#endif
  splinterdb_cfg.use_stats                = props.GetIntProperty("splinterdb.use_stats");
  splinterdb_cfg.reclaim_threshold        = props.GetIntProperty("splinterdb.reclaim_threshold");
#ifdef SPLINTERDB_MAX_KEY_SIZE
  splinterdb_cfg.authentication_debug_mode = props.GetIntProperty("splinterdb.authentication_debug_mode") == 1;
#endif

  maybe_register_thread(nullptr);

  if (preloaded) {
    assert(!splinterdb_open(&splinterdb_cfg, &spl));
  } else {
    assert(!splinterdb_create(&splinterdb_cfg, &spl));
  }
}

SplinterDB::~SplinterDB()
{
#ifdef SPLINTERDB_MAX_KEY_SIZE
  splinterdb_close(spl);
#else
  splinterdb_close(&spl);
#endif
  maybe_deregister_thread(nullptr);
}

void SplinterDB::Init()
{
  maybe_register_thread(spl);
}

void SplinterDB::Close()
{
  maybe_deregister_thread(spl);
}

int SplinterDB::Read(const string &table,
                     const string &key,
                     const vector<string> *fields,
                     vector<KVPair> &result) {
  splinterdb_lookup_result  lookup_result;
  splinterdb_lookup_result_init(spl, &lookup_result, 0, NULL);
  slice key_slice = slice_create(key.size(), key.c_str());
  //cout << "lookup " << key << endl;
  assert(!splinterdb_lookup(spl, key_slice, &lookup_result));
  //cout << "done lookup " << key << endl;
  splinterdb_lookup_result_deinit(&lookup_result);
  return DB::kOK;
}

int SplinterDB::Scan(const string &table,
                     const string &key, int len,
                     const vector<string> *fields,
                     vector<vector<KVPair>> &result) {
  assert(fields == NULL);

  slice key_slice = slice_create(key.size(), key.c_str());

  splinterdb_iterator *itor;
  assert(!splinterdb_iterator_init(spl, &itor, key_slice));
  for (int i = 0; i < len; i++) {
    if (!splinterdb_iterator_valid(itor)) {
      break;
    }
    slice key, val;
    splinterdb_iterator_get_current(itor, &key, &val);
    splinterdb_iterator_next(itor);
  }
  assert(!splinterdb_iterator_status(itor));
  splinterdb_iterator_deinit(itor);

  return DB::kOK;
}

int SplinterDB::Update(const string &table,
                       const string &key,
                       vector<KVPair> &values) {
  return Insert(table, key, values);
}

int SplinterDB::Insert(const string &table, const string &key, vector<KVPair> &values) {
  assert(values.size() == 1);

  std::string val = values[0].second;
  slice key_slice = slice_create(key.size(), key.c_str());
  slice val_slice = slice_create(val.size(), val.c_str());
  //cout << "insert " << key << endl;
  assert(!splinterdb_insert(spl, key_slice, val_slice));
  //cout << "done insert " << key << endl;

  return DB::kOK;
}

int SplinterDB::Delete(const string &table, const string &key) {
  slice key_slice = slice_create(key.size(), key.c_str());
  assert(!splinterdb_delete(spl, key_slice));

  return DB::kOK;
}

} // ycsbc
