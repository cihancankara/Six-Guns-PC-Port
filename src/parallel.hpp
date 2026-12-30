#pragma once
#include <algorithm>
#ifdef _WIN32
#include <execution>
#elif defined(__APPLE__)
#include <dispatch/dispatch.h>
#endif
namespace sg {
// The batches only touch disjoint rows while the owner is parked. Use
// libdispatch on Intel macOS, where libc++ lacks the parallel STL backend.
template <typename It, typename Work>
void parallelFor(It first,It last,Work work) {
#if defined(_WIN32)
    std::for_each(std::execution::par,first,last,work);
#elif defined(__APPLE__)
    struct Job { It first; Work* work; } job{first,&work};
    dispatch_apply_f(size_t(last-first),dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),
        &job, [](void* p,size_t i) { auto& j=*static_cast<Job*>(p); (*j.work)(j.first[i]); });
#else
    std::for_each(first,last,work);
#endif
}
}
