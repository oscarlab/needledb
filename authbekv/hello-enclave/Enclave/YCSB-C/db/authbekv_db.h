//
//  authbekv_db.h
//  YCSB-C
//

#ifndef YCSB_C_AUTHBEKV_DB_H_
#define YCSB_C_AUTHBEKV_DB_H_

#include "core/db.h"

#include <iostream>
#include <string>
#include "core/properties.h"

extern "C" {
#include "authbekv.h"
#include "splinterdb/splinterdb.h"
}


//using std::cout;
//using std::endl;

namespace ycsbc {

class AuthBeKV : public DB {
public:
  AuthBeKV(utils::Properties &props, bool preloaded);
  ~AuthBeKV();

  void Init();
  void Close();
  void WaitForBackgroundTasks();

  int Read(const std::string &table, const std::string &key,
           const std::vector<std::string> *fields,
           std::vector<KVPair> &result);

  int Scan(const std::string &table, const std::string &key,
           int len, const std::vector<std::string> *fields,
           std::vector<std::vector<KVPair>> &result);

  int Update(const std::string &table, const std::string &key,
             std::vector<KVPair> &values);

  int Insert(const std::string &table, const std::string &key,
             std::vector<KVPair> &values);

  int Delete(const std::string &table, const std::string &key);

private:
  splinterdb_config         splinterdb_cfg;
  data_config               data_cfg;
  splinterdb               *spl;
  uint64_t                  total_insert_time{0};
  uint64_t                  total_insert_count{0};
};

} // ycsbc

#endif // YCSB_C_AUTHBEKV_DB_H_
