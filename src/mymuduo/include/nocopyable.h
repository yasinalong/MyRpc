#ifndef NOCOPYABLE_H
#define NOCOPYABLE_H

//实现一个不可复制的类
class nocopyable
{
public:
    nocopyable(const nocopyable&) = delete;
    nocopyable& operator=(const nocopyable&) = delete;
protected:
    nocopyable() = default;
    ~nocopyable() = default;
};
#endif // NOCOPYABLE_H