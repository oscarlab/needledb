//
//  authbekv_db.cc
//  YCSB-C
//
//  Created by Yizheng Jiao on 3/20/2022.
//

#include "db/authbekv_db.h"
extern "C" {
#include "authbekv.h"
#include "splinterdb/splinterdb.h"
#include "splinterdb/default_data_config.h"

int sgx_printf(const char *fmt, ...);

}

#include <string>
#include <vector>
#include <cassert>

using std::string;
using std::vector;

namespace ycsbc {

AuthBeKV::AuthBeKV(utils::Properties &props, bool preloaded) {
  uint64_t max_key_size = props.GetIntProperty("splinterdb.max_key_size");
  memset(&splinterdb_cfg, 0, sizeof(splinterdb_config));
  default_data_config_init(max_key_size, &data_cfg);
  splinterdb_cfg.filename                 = props.GetProperty("splinterdb.filename").c_str();
  splinterdb_cfg.cache_size               = props.GetIntProperty("authbekv.enclave_cache_size_mb") * 1024 * 1024;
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
  splinterdb_cfg.use_filter               = (props.GetIntProperty("splinterdb.use_filter") == 1);
  splinterdb_cfg.filter_remainder_size    = props.GetIntProperty("splinterdb.filter_remainder_size");
  splinterdb_cfg.filter_index_size        = props.GetIntProperty("splinterdb.filter_index_size");
  splinterdb_cfg.use_log                  = props.GetIntProperty("splinterdb.use_log");
  splinterdb_cfg.authentication_debug_mode              = (props.GetIntProperty("splinterdb.authentication_debug_mode") == 1);
  splinterdb_cfg.memtable_capacity        = props.GetIntProperty("splinterdb.memtable_capacity");
  splinterdb_cfg.fanout                   = props.GetIntProperty("splinterdb.fanout");
  splinterdb_cfg.max_branches_per_node    = props.GetIntProperty("splinterdb.max_branches_per_node");
  splinterdb_cfg.use_stats                = props.GetIntProperty("splinterdb.use_stats");
  splinterdb_cfg.reclaim_threshold        = props.GetIntProperty("splinterdb.reclaim_threshold");

  assert(!authbekv_setup(&splinterdb_cfg, spl, preloaded));

  if (!splinterdb_cfg.use_filter) {
    sgx_printf("Filter is disabled in authbeKV\n");
  }
  if (splinterdb_cfg.authentication_debug_mode) {
    sgx_printf("splinterdb_cfg.authentication_debug_mode=%d\n", splinterdb_cfg.authentication_debug_mode);
  }
}

AuthBeKV::~AuthBeKV()
{
  //cout << "average insert latency is " << total_insert_time * 1.0 / total_insert_count << std::endl;
  assert(!authbekv_teardown());
}

void AuthBeKV::Init()
{
  assert(!authbekv_init());
}

void AuthBeKV::Close()
{
  assert(!authbekv_close());
}

void AuthBeKV::WaitForBackgroundTasks()
{
  assert(!authbekv_wait_for_background_tasks());
}

int AuthBeKV::Read(const string &table,
                     const string &key,
                     const vector<string> *fields,
                     vector<KVPair> &result) {
  if (authbekv_read(key.c_str(), key.size())) {
    return DB::kErrorNoData;
  }
  return DB::kOK;
}

int AuthBeKV::Scan(const string &table,
                     const string &key, int len,
                     const vector<string> *fields,
                     vector<vector<KVPair>> &result) {
  assert(fields == NULL);
  assert(!authbekv_scan(key.c_str(), key.size(), len));
  return DB::kOK;
}

int AuthBeKV::Update(const string &table,
                       const string &key,
                       vector<KVPair> &values) {
  return Insert(table, key, values);
}

int AuthBeKV::Insert(const string &table, const string &key, vector<KVPair> &values) {
  assert(values.size() == 1);
  //auto start = std::chrono::steady_clock::now();

  std::string val = values[0].second;
  //cout << "insert " << key << endl;
  assert(!authbekv_insert(key.c_str(), key.size(), val.c_str(), val.size()));
  //cout << "done insert " << key << endl;
  //auto end = std::chrono::steady_clock::now();
  //total_insert_time += std::chrono::duration_cast<std::chrono::microseconds>(end - start).count(); 
  //total_insert_count += 1;
  return DB::kOK;
}

int AuthBeKV::Delete(const string &table, const string &key) {
  assert(!authbekv_delete(key.c_str(), key.size()));
  return DB::kOK;
}

} // ycsbc
