#include "uniform_generator.h"
#include <pthread.h>


namespace ycsbc {
    // Allocates storage for static variables.
    pthread_mutex_t UniformGenerator::mtx_ = PTHREAD_MUTEX_INITIALIZER;
    
    std::list<UniformGenerator*> UniformGenerator::free_list_;
    
}
