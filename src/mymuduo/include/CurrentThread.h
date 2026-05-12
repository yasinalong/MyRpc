#ifndef CURRENT_THREAD_H
#define CURRENT_THREAD_H
#include <unistd.h>
#include <sys/syscall.h>
namespace CurrentThread
{
    // internal
    extern __thread int t_cachedTid; // 线程局部存储，保存线程 ID 的缓存变量

    void cacheTid(); // 缓存线程 ID 的函数

    //获取当前线程的线程 ID
    inline int tid()
    {
        if (__builtin_expect(t_cachedTid == 0, 0)) // 如果缓存的线程 ID 为 0，说明还没有缓存,语义优化：告诉编译器这个条件很少发生
        {
            cacheTid(); // 缓存线程 ID
        }
        return t_cachedTid; // 返回缓存的线程 ID
    }
    size_t tidStringLength(); // 获取线程 ID 字符串的实际长度，不包含结尾的 null
    const char* tidString(); // 获取线程 ID 的字符串表示
}

#endif  // CURRENT_THREAD_H