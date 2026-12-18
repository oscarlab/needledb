//
//  ycsbc.cc
//  YCSB-C
//
//  Created by Jinglei Ren on 12/19/14.
//  Copyright (c) 2014 Jinglei Ren <jinglei@ren.systems>.
//

#include <cstring>
#include <string>
#include <iostream>
#include <vector>
#include "core/utils.h"
#include "core/timer.h"
#include "core/client.h"
#include "core/core_workload.h"
#include "db/db_factory.h"
#include "needledb_measurement.h"

//#include "platform.h"

#include <stdlib.h>
#include <pthread.h>

extern "C" int sgx_printf(const char *fmt, ...);
extern "C" int sig_warmup_thread_context(void);
extern "C" void authbekv_sleep(int sec);
#include "checkpoint.h"

using namespace std;

typedef struct WorkloadProperties {
  string filename;
  bool preloaded;
  utils::Properties props;
} WorkloadProperties;

std::map<string, string> default_props = {
  {"threadcount", "1"},
  {"dbname", "basic"},
  {"progress", "none"},

  //
  // Basicdb config defaults
  //
  {"basicdb.verbose", "0"},

  //
  // splinterdb config defaults
  //
  {"splinterdb.filename", "splinterdb.db"},
  {"splinterdb.cache_size_mb", "4096"},
  {"splinterdb.disk_size_gb", "128"},

  {"splinterdb.max_key_size", "24"},
  {"splinterdb.use_log", "1"},

  // All these options use splinterdb's internal defaults
  {"splinterdb.page_size", "0"},
  {"splinterdb.extent_size", "0"},
  {"splinterdb.io_flags", "0"},
  {"splinterdb.io_perms", "0"},
  {"splinterdb.io_async_queue_depth", "0"},
  {"splinterdb.cache_use_stats", "0"},
  {"splinterdb.cache_logfile", "0"},
  {"splinterdb.btree_rough_count_height", "0"},
  {"splinterdb.use_filter", "1"},
  {"splinterdb.filter_remainder_size", "0"},
  {"splinterdb.filter_index_size", "0"},
  {"splinterdb.memtable_capacity", "0"},
  {"splinterdb.fanout", "0"},
  {"splinterdb.max_branches_per_node", "0"},
  {"splinterdb.use_stats", "0"},
  {"splinterdb.reclaim_threshold", "0"},
  {"splinterdb.authentication_debug_mode", "0"},

  {"rocksdb.database_filename", "/mnt/rocksdb.db"},

  // Default enclave cache size
  {"authbekv.enclave_cache_size_mb", "80"}
};

void exit(int line) {
  sgx_printf("exit is not implemented, from %d\n", line);
  //platform_assert(0);
  *(int*)(0) = 0;
}

void UsageMessage(const char *command);
bool StrStartWith(const char *str, const char *pre);
void ParseCommandLine(int argc, const char *argv[], utils::Properties &props, WorkloadProperties &load_workload, vector<WorkloadProperties> &run_workloads);

typedef enum progress_mode {
  no_progress,
  hash_progress,
  percent_progress,
} progress_mode;

typedef struct load_start_gate {
  pthread_mutex_t mutex;
  pthread_cond_t ready_condition;
  pthread_cond_t start_condition;
  unsigned int ready_workers;
  bool release_workers;
} load_start_gate_t;

static inline void ReportProgress(progress_mode pmode, uint64_t total_ops, volatile uint64_t *global_op_counter, uint64_t stepsize, volatile uint64_t *last_printed)
{
  uint64_t old_counter = __sync_fetch_and_add(global_op_counter, stepsize);
  uint64_t new_counter = old_counter + stepsize;
  if (100 * old_counter / total_ops != 100 * new_counter / total_ops) {
    if (pmode == hash_progress) {
      //cout << "#" << flush;
      sgx_printf("#\n");
    } else if (pmode == percent_progress) {
      uint64_t my_percent = 100 * new_counter / total_ops;
      while (*last_printed + 1 != my_percent) {}
      //cout << 100 * new_counter / total_ops << "%\r" << flush;
      sgx_printf("%d\%\n", 100 * new_counter / total_ops);
      *last_printed = my_percent;
    }
  }
}

static inline void ProgressUpdate(progress_mode pmode, uint64_t total_ops, volatile uint64_t *global_op_counter, uint64_t i, volatile uint64_t *last_printed)
{
  uint64_t sync_interval = 0 < total_ops / 1000 ? total_ops / 1000 : 1;
  if ((i % sync_interval) == 0) {
    ReportProgress(pmode, total_ops, global_op_counter, sync_interval, last_printed);
  }
}

static inline void ProgressFinish(progress_mode pmode, uint64_t total_ops, volatile uint64_t *global_op_counter, uint64_t i, volatile uint64_t *last_printed)
{
  uint64_t sync_interval = 0 < total_ops / 1000 ? total_ops / 1000 : 1;
  ReportProgress(pmode, total_ops, global_op_counter, i % sync_interval, last_printed);
}

typedef struct thread_extra {
  ycsbc::DB *db_;
  ycsbc::CoreWorkload *wl_;
  uint64_t num_ops_;
  bool is_loading_;
  progress_mode pmode_;
  uint64_t total_ops_;
  volatile uint64_t *global_op_counter_;
  volatile uint64_t *last_printed_;
  load_start_gate_t *start_gate_;
  uint64_t oks_;
} thread_extra_t;

void* DelegateClient(void *arg) {
  thread_extra_t *extra = (thread_extra*)arg;

  extra->db_->Init();
  ycsbc::Client client(*(extra->db_), *(extra->wl_));

  if (extra->start_gate_ != NULL) {
    /*
     * Fault in this worker's AES-GCM context, implementation pages, and 4 KiB
     * temporary output before it contributes to ready_workers.  The load timer
     * starts only after every worker has completed this warmup.
     */
    int warmup_rc = sig_warmup_thread_context();
    if (warmup_rc != 0) {
      sgx_printf("AES-GCM worker warmup failed: %d\n", warmup_rc);
      exit(__LINE__);
    }
    sgx_printf("AES-GCM worker warmed before load gate\n");

    load_start_gate_t *gate = extra->start_gate_;
    pthread_mutex_lock(&gate->mutex);
    gate->ready_workers++;
    pthread_cond_signal(&gate->ready_condition);
    while (!gate->release_workers) {
      pthread_cond_wait(&gate->start_condition, &gate->mutex);
    }
    pthread_mutex_unlock(&gate->mutex);
  }

  extra->oks_ = 0;

  if (extra->is_loading_) {
    for (uint64_t i = 0; i < extra->num_ops_; ++i) {
      extra->oks_ += client.DoInsert();
      ProgressUpdate(extra->pmode_, extra->total_ops_, extra->global_op_counter_, i, extra->last_printed_);
    }
  } else {
    for (uint64_t i = 0; i < extra->num_ops_; ++i) {
      extra->oks_ += client.DoTransaction();
      ProgressUpdate(extra->pmode_, extra->total_ops_, extra->global_op_counter_, i, extra->last_printed_);
    }
  }
  ProgressFinish(extra->pmode_, extra->total_ops_, extra->global_op_counter_, extra->num_ops_, extra->last_printed_);
  extra->db_->Close();
  sgx_printf("Workload is done\n");
  return NULL;
}

extern "C"
int ycsb_scan_test(const int argc, const char *argv[], const char* key_name) {
  utils::Properties props;
  WorkloadProperties load_workload;
  vector<WorkloadProperties> run_workloads;
  ParseCommandLine(argc, argv, props, load_workload, run_workloads);

  const unsigned int num_threads = stoi(props.GetProperty("threadcount", "1"));
  progress_mode pmode = no_progress;
  if (props.GetProperty("progress", "none") == "hash") {
    pmode = hash_progress;
  } else if (props.GetProperty("progress", "none") == "percent") {
    pmode = percent_progress;
  }

  pthread_t* threads = (pthread_t*)malloc(sizeof(pthread_t)*num_threads);
  thread_extra_t * load_args = (thread_extra_t*)malloc(sizeof(thread_extra_t)*num_threads);

  uint64_t record_count;
  uint64_t total_ops;
  uint64_t sum;
  utils::Timer<double> timer;

  ycsbc::DB *db = ycsbc::DBFactory::CreateDB(props, load_workload.preloaded);
  if (!db) {
    //cout << "Unknown database name " << props["dbname"] << endl;
    sgx_printf("Unknown database name %s\n", props["dbname"]);
    exit(__LINE__);
  }

  const std::string key(key_name);
  vector<std::pair<std::string, std::string>> result_holder;

  db->Read("table", key, NULL, result_holder);
  delete db;
  return 0;
}

extern "C"
int ycsb_test(const int argc, const char *argv[]) {
  utils::Properties props;
  WorkloadProperties load_workload;
  vector<WorkloadProperties> run_workloads;
  ParseCommandLine(argc, argv, props, load_workload, run_workloads);

  const unsigned int num_threads = stoi(props.GetProperty("threadcount", "1"));
  progress_mode pmode = no_progress;
  if (props.GetProperty("progress", "none") == "hash") {
    pmode = hash_progress;
  } else if (props.GetProperty("progress", "none") == "percent") {
    pmode = percent_progress;
  }

  pthread_t* threads = (pthread_t*)malloc(sizeof(pthread_t)*num_threads);
  thread_extra_t * load_args = (thread_extra_t*)malloc(sizeof(thread_extra_t)*num_threads);

  uint64_t record_count;
  uint64_t total_ops;
  uint64_t sum;
  utils::Timer<double> timer;

  ycsbc::DB *db = ycsbc::DBFactory::CreateDB(props, load_workload.preloaded);
  if (!db) {
    //cout << "Unknown database name " << props["dbname"] << endl;
    sgx_printf("Unknown database name %s\n", props["dbname"]);
    exit(__LINE__);
  }


  record_count = stoi(load_workload.props[ycsbc::CoreWorkload::RECORD_COUNT_PROPERTY]);
  uint64_t batch_size = sqrt(record_count);
  if (record_count / batch_size < num_threads)
    batch_size = record_count / num_threads;
  if (batch_size < 1)
    batch_size = 1;

  ycsbc::BatchedCounterGenerator key_generator(load_workload.preloaded ? record_count : 0, batch_size);
  ycsbc::CoreWorkload wls[num_threads];
  for (unsigned int i = 0; i < num_threads; ++i) {
    wls[i].InitLoadWorkload(load_workload.props, num_threads, i, &key_generator);
  }

  // Perform the Load phase
  if (!load_workload.preloaded) {
    load_start_gate_t load_start_gate = {};
    pthread_mutex_init(&load_start_gate.mutex, NULL);
    pthread_cond_init(&load_start_gate.ready_condition, NULL);
    pthread_cond_init(&load_start_gate.start_condition, NULL);
    {
      sgx_printf("# Loading records:\t %ld\n", record_count);
      uint64_t load_progress = 0;
      uint64_t last_printed = 0;
      for (unsigned int i = 0; i < num_threads; ++i) {
        uint64_t start_op = (record_count * i) / num_threads;
        uint64_t end_op = (record_count * (i + 1)) / num_threads;
        load_args[i].db_ = db;
        load_args[i].wl_ = &wls[i];
        load_args[i].num_ops_ = end_op - start_op;
        load_args[i].is_loading_ = true;
        load_args[i].pmode_ = pmode;
        load_args[i].total_ops_ = record_count;
        load_args[i].global_op_counter_ = &load_progress;
        load_args[i].last_printed_ = &last_printed;
        load_args[i].start_gate_ = &load_start_gate;
        pthread_create(&threads[i], NULL, &DelegateClient, (void *)&load_args[i]);
      }

      pthread_mutex_lock(&load_start_gate.mutex);
      while (load_start_gate.ready_workers != num_threads) {
        pthread_cond_wait(&load_start_gate.ready_condition,
                          &load_start_gate.mutex);
      }
      pthread_mutex_unlock(&load_start_gate.mutex);

      /*
       * All loader threads have registered with SplinterDB and warmed their
       * AES-GCM context.  Give monitor_sgx_epc.py time to observe the marker
       * and enable/reset its BPF counters before releasing any inserts.
       */
      sgx_printf("# Load operations begin:\t %ld\n", record_count);
      authbekv_sleep(1);
      needledb_measurement_load_begin();
      timer.Start();

      pthread_mutex_lock(&load_start_gate.mutex);
      load_start_gate.release_workers = true;
      pthread_cond_broadcast(&load_start_gate.start_condition);
      pthread_mutex_unlock(&load_start_gate.mutex);

      sum = 0;
      for (unsigned int i = 0; i < num_threads; ++i) {
         pthread_join(threads[i], NULL);
         sum += load_args[i].oks_;
      }
      if (pmode != no_progress) {
         //cout << "\n";
         sgx_printf("\n");
      }
    }
    db->WaitForBackgroundTasks();
    needledb_measurement_load_end();
    double load_duration = timer.End();
    sgx_printf("# Load operations end:\t %ld\n", record_count);
    authbekv_sleep(1);
    pthread_cond_destroy(&load_start_gate.start_condition);
    pthread_cond_destroy(&load_start_gate.ready_condition);
    pthread_mutex_destroy(&load_start_gate.mutex);
    //cerr << "# Load throughput (KTPS)" << endl;
    //cerr << props["dbname"] << '\t' << load_workload.filename << '\t' << num_threads << '\t';
    //cerr << sum / load_duration / 1000 << endl;
    sgx_printf("# Load throughput (KTPS)\n");
    sgx_printf("%s, filename=%s, num_thread=%d, time=%lf(ns)\n", props["dbname"], load_workload.filename, num_threads, load_duration);
    sgx_printf("Throughput\t=%f\n", sum * 1e6 / load_duration);
  }

  free(threads);
  free(load_args);


  pthread_t* work_threads = (pthread_t*)malloc(sizeof(pthread_t)*num_threads);
  thread_extra_t * work_args = (thread_extra_t*)malloc(sizeof(thread_extra_t)*num_threads);

  // Perform any Run phases
  for (unsigned int i = 0; i < run_workloads.size(); i++) {
    auto workload = run_workloads[i];
    for (unsigned int i = 0; i < num_threads; ++i) {
      wls[i].InitRunWorkload(workload.props, num_threads, i);
    }
    total_ops = stoi(workload.props[ycsbc::CoreWorkload::OPERATION_COUNT_PROPERTY]);

    /*
     * Keep the transaction marker outside the timed interval and pause before
     * creating worker threads.  This gives monitor_sgx_epc.py enough time to
     * enable/reset its BPF counters, matching the load-start barrier above.
     * When authbekv.sh enables warmup, the first marker starts one EPC interval
     * that covers both the warmup and the measured transaction phase.
     */
    sgx_printf("# Transaction operations begin:\t %s\t%lu\n",
               workload.filename.c_str(),
               total_ops);
    authbekv_sleep(1);
    needledb_measurement_load_begin();
    timer.Start();
    {
      //cerr << "# Transaction count:\t" << total_ops << endl;
      sgx_printf("# Transaction count:\t %lu\n", total_ops);
      uint64_t run_progress = 0;
      uint64_t last_printed = 0;
      for (unsigned int i = 0; i < num_threads; ++i) {
        uint64_t start_op = (total_ops * i) / num_threads;
        uint64_t end_op = (total_ops * (i + 1)) / num_threads;

        work_args[i].db_ = db;
        work_args[i].wl_ = &wls[i];
        work_args[i].num_ops_ = end_op - start_op;
        work_args[i].is_loading_ = false;
        work_args[i].pmode_ = pmode;
        work_args[i].total_ops_ = total_ops;
        work_args[i].global_op_counter_ = &run_progress;
        work_args[i].last_printed_ = &last_printed;
        work_args[i].start_gate_ = NULL;
        pthread_create(&work_threads[i], NULL, &DelegateClient, (void *)&work_args[i]);
      }
      sum = 0;
      for (unsigned int i = 0; i < num_threads; ++i) {
        pthread_join(work_threads[i], NULL);
        sum += work_args[i].oks_;
        wls[i].DeInitRunWorkload();
      }
      if (pmode != no_progress) {
        //cout << "\n";
        sgx_printf("\n");
      }
    }
    db->WaitForBackgroundTasks();
    needledb_measurement_load_end();
    double run_duration = timer.End();

    if (i + 1 == run_workloads.size()) {
      sgx_printf("# Transaction operations end:\t %s\t%lu\n",
                 workload.filename.c_str(),
                 total_ops);
      authbekv_sleep(1);
    }


    sgx_printf("# Transaction throughput (KTPS)\n");
    sgx_printf("%s, filename=%s, num_thread=%d, time=%lf(ns)\n", props["dbname"], workload.filename, num_threads, run_duration);
    sgx_printf("Throughput\t=%f\n", sum * 1e6 / run_duration);

    //cerr << "# Transaction throughput (KTPS)" << endl;
    //cerr << props["dbname"] << '\t' << workload.filename << '\t' << num_threads << '\t';
    //cerr << sum / run_duration / 1000 << endl;
  }

  delete db;
  free(work_threads);
  free(work_args);

  return 0;
}

void ParseCommandLine(int argc, const char *argv[], utils::Properties &props, WorkloadProperties &load_workload, vector<WorkloadProperties> &run_workloads) {
  bool saw_load_workload = false;
  WorkloadProperties *last_workload = NULL;
  int argindex = 1;

  for (auto const & kv : default_props) {
    auto key = kv.first;
    auto val = kv.second;
    props.SetProperty(key, val);
  }

  while (argindex < argc && StrStartWith(argv[argindex], "-")) {
    if (strcmp(argv[argindex], "-threads") == 0) {
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("threadcount", argv[argindex]);
      argindex++;
    } else if (strcmp(argv[argindex], "-db") == 0) {
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("dbname", argv[argindex]);
      strncpy(checkpoint_db_id_global, argv[argindex], CHECKPOINT_DB_ID_MAX - 1);
      checkpoint_db_id_global[CHECKPOINT_DB_ID_MAX - 1] = '\0';
      argindex++;
    } else if (strcmp(argv[argindex], "--dump-checkpoint") == 0) {
      if (props["dbname"] != "authbekv") {
        sgx_printf("Option --dump-checkpoint is only valid for NeedleDB\n");
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      checkpoint_dump_enabled = 1;
      argindex++;
    } else if (strcmp(argv[argindex], "--verify-checkpoint") == 0) {
      if (props["dbname"] != "authbekv") {
        sgx_printf("Option --verify-checkpoint is only valid for NeedleDB\n");
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      if (!checkpoint_parse_verify_blob(argv[argindex])) {
        sgx_printf("Failed to parse --verify-checkpoint blob: %s\n", argv[argindex]);
        exit(__LINE__);
      }
      checkpoint_verify_enabled = 1;
      argindex++;
    } else if (strcmp(argv[argindex], "-no-filter") == 0) {
      // this is splinterdb exclusive, assert that the db is splinterdb
      if (props["dbname"] != "authbekv") {
        sgx_printf("Option -no-filter is only valid for SplinterDB\n");
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("splinterdb.use_filter", "0");
      argindex++;
    } else if (strcmp(argv[argindex], "-authentication-debug-mode") == 0) {
      if (props["dbname"] != "authbekv") {
        sgx_printf("Option -authentication-debug-mode is only valid for NeedleDB\n");
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("splinterdb.authentication_debug_mode", "1");
      argindex++;
    } else if (strcmp(argv[argindex], "-progress") == 0) {
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("progress", argv[argindex]);
      argindex++;
    } else if (strcmp(argv[argindex], "-host") == 0) {
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("host", argv[argindex]);
      argindex++;
    } else if (strcmp(argv[argindex], "-port") == 0) {
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("port", argv[argindex]);
      argindex++;
    } else if (strcmp(argv[argindex], "-slaves") == 0) {
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      props.SetProperty("slaves", argv[argindex]);
      argindex++;
    } else if (strcmp(argv[argindex], "-W") == 0
               || strcmp(argv[argindex], "-P") == 0
               || strcmp(argv[argindex], "-L") == 0) {
      WorkloadProperties workload;
      if (saw_load_workload) {
	workload = load_workload;
      }
      workload.preloaded = strcmp(argv[argindex], "-P") == 0;
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      workload.filename.assign(argv[argindex]);
      //ifstream input(argv[argindex]);
      try {
        sgx_printf("%s load file %s\n", __func__, argv[argindex]);
        int pos = std::string(argv[argindex]).find("/");
        if (pos == std::string::npos) {
          exit(__LINE__);
        }
        std::string spec_name = std::string(argv[argindex]).substr(pos+1);
        workload.props.Load(spec_name);
      } catch (const string &message) {
        sgx_printf("%s\n", message);
        exit(__LINE__);
      }
      //input.close();
      argindex++;
      if (strcmp(argv[argindex-2], "-W") == 0) {
        run_workloads.push_back(workload);
        last_workload = &run_workloads[run_workloads.size()-1];
      } else if (saw_load_workload) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      } else {
        saw_load_workload = true;
        load_workload = workload;
        last_workload = &load_workload;
      }
    } else if (strcmp(argv[argindex], "-p") == 0
               || strcmp(argv[argindex], "-w") == 0) {
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      std::string propkey = argv[argindex];
      argindex++;
      if (argindex >= argc) {
        UsageMessage(argv[0]);
        exit(__LINE__);
      }
      std::string propval = argv[argindex];
      if (strcmp(argv[argindex-2], "-w") == 0) {
        if (last_workload) {
          last_workload->props.SetProperty(propkey, propval);
        } else {
          UsageMessage(argv[0]);
          exit(__LINE__);
        }
      } else {
        props.SetProperty(propkey, propval);
      }
      argindex++;
    } else {
      //cout << "Unknown option '" << argv[argindex] << "'" << endl;
      sgx_printf("Unknown option '%s'", argv[argindex]);
      exit(__LINE__);
    }
  }

  if (argindex == 1 || argindex != argc || !saw_load_workload) {
    UsageMessage(argv[0]);
    exit(__LINE__);
  }
}

void UsageMessage(const char *command) {
}

inline bool StrStartWith(const char *str, const char *pre) {
  return strncmp(str, pre, strlen(pre)) == 0;
}
