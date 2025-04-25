//
//  uniform_generator.h
//  YCSB-C
//
//  Created by Jinglei Ren on 12/6/14.
//  Copyright (c) 2014 Jinglei Ren <jinglei@ren.systems>.
//

#ifndef YCSB_C_UNIFORM_GENERATOR_H_
#define YCSB_C_UNIFORM_GENERATOR_H_

#include "generator.h"
#include <pthread.h>
#include <list>
#include <random>

namespace ycsbc {

class UniformGenerator : public Generator<uint64_t> {
 public:
  // Both min and max are inclusive
  static UniformGenerator* get(std::default_random_engine &generator, uint64_t min, uint64_t max) {
    pthread_mutex_lock(&mtx_);
    if(free_list_.empty()) {
      pthread_mutex_unlock(&mtx_);
      return new UniformGenerator(generator, min, max);
    } else {
      UniformGenerator* output = free_list_.front();
      free_list_.pop_front();
      pthread_mutex_unlock(&mtx_);
      output->update(generator, min, max);
      return output;
    }
  }

  static void unget(UniformGenerator* uniform_generator) {
    pthread_mutex_lock(&mtx_);
    free_list_.push_back(uniform_generator);
    pthread_mutex_unlock(&mtx_);
    return;
  }

  void update(std::default_random_engine &generator, uint64_t min, uint64_t max) {
    generator_ = generator;
    dist_.param(std::uniform_int_distribution<uint64_t>::param_type(min, max));
  }
  
  uint64_t Next();
  uint64_t Last();
  
 private:
  std::default_random_engine &generator_;
  std::uniform_int_distribution<uint64_t> dist_;
  uint64_t last_int_;

  static std::list<UniformGenerator*> free_list_;
  static pthread_mutex_t mtx_;
  

  UniformGenerator(std::default_random_engine &generator, uint64_t min, uint64_t max) :
    generator_(generator),
    dist_(min, max)
  {
    Next();
  }
};

inline uint64_t UniformGenerator::Next() {
  return last_int_ = dist_(generator_);
}

inline uint64_t UniformGenerator::Last() {
  return last_int_;
}

} // ycsbc

#endif // YCSB_C_UNIFORM_GENERATOR_H_

