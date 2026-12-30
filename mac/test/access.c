#include "static_abi.h"
// Test the same memory helpers the generated C code uses, across a C/C++ boundary.
uint64_t check_access(uint8_t* permissions, uint8_t* data, uint64_t addr, int write) {
    SgState state = {0};
    state.memory=data;
    state.permissions=permissions;
    if(write) sg_store64(&state,addr,42);
    return sg_load64(&state,addr);
}
