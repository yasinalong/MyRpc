#ifndef LOCKQUEUE_H
#define LOCKQUEUE_H
#include <queue>
#include <mutex>
#include <condition_variable>
template <typename T>
class LockQueue
{
public:
    void push(const T& value)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _queue.push(value);
        _cond.notify_one();
    }
    T pop()
    {
        std::unique_lock<std::mutex> lock(_mutex);
        while (_queue.empty())
        {
            _cond.wait(lock);
        }
        T value = _queue.front();
        _queue.pop();
        return value;
    }
private:
    std::queue<T> _queue;
    std::mutex _mutex;
    std::condition_variable _cond;
};
#endif // LOCKQUEUE_H