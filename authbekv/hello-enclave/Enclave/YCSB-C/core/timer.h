//
//  timer.h
//  YCSB-C
//
//  Created by Jinglei Ren on 12/19/14.
//  Copyright (c) 2014 Jinglei Ren <jinglei@ren.systems>.
//

#ifndef YCSB_C_TIMER_H_
#define YCSB_C_TIMER_H_

extern "C" uint64_t sgx_host_nanos();

namespace utils {

template <typename T>
class Timer {
 public:
  void Start() {
    time_ = sgx_host_nanos();
  }

  T End() {
    return sgx_host_nanos() - time_;
  }

 private:
  unsigned long time_;
};

} // utils

#endif // YCSB_C_TIMER_H_

