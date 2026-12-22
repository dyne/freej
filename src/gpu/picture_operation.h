#pragma once
#include "device_owner.h"
#include <exception>
namespace freej_gpu {
// Graph-local host/encoding failures cancel this graph, without declaring the
// device lost. ResourcePool's actual submit/wait-loss callbacks still retire it.
template<class Work>
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
bool picture_operation(DeviceOwner &owner,std::uint64_t epoch,Work &&work) {
  std::exception_ptr failure;
  const bool admitted=owner.operate(epoch,[&](auto *device){
    try {work(device);}catch(...){failure=std::current_exception();}
  });
  if(failure)std::rethrow_exception(failure);
  return admitted;
}
}
