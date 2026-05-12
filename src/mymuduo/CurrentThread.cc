#include "CurrentThread.h"
#include <cstdio>

namespace CurrentThread
{
    __thread int t_cachedTid = 0; // 线程局部存储，初始化为 0
    __thread char t_tidString[32]; // 线程局部存储，保存线程 ID 的字符串表示
    __thread size_t t_tidStringLength = 0; // 线程 ID 字符串的实际长度，不包含结尾的 null

    void cacheTid()
    {
        if(t_cachedTid == 0) // 如果缓存的线程 ID 为 0，说明还没有缓存
        {
            t_cachedTid = static_cast<int>(::syscall(SYS_gettid)); // 使用系统调用获取线程 ID，并缓存到 t_cachedTid 中
        }
    }
    size_t tidStringLength()
    {
        if (t_tidStringLength == 0)
        {
            t_tidStringLength = static_cast<size_t>(snprintf(t_tidString, sizeof(t_tidString), "%5d ", tid()));
        }
        return t_tidStringLength; // 返回线程 ID 字符串的实际长度，不包含结尾的 null
    }
    const char* tidString()
    {
        if (t_tidStringLength == 0)
        {
            (void)tidStringLength();
        }
        return t_tidString; // 返回线程 ID 的字符串表示
    }
}