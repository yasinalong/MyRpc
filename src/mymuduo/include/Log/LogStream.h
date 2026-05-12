#ifndef LOGSTREAM_H
#define LOGSTREAM_H

#include <cstddef>
#include <cstring>
#include <string>

const int kSmallBuffer = 4000;
const int kLargeBuffer = 4000 * 1000;
template <int SIZE>
class FixedBuffer
{
public:
    // 构造时把写指针指向缓冲区起始位置。
    FixedBuffer()
        : cur_(data_)
    {
    }
    ~FixedBuffer()
    {
    }

    // 把数据追加到缓冲区末尾，空间不足时不写入。
    void append(const char * /*restrict*/ buf, size_t len)
    {
        if (static_cast<size_t>(avail()) > len)
        {
            memcpy(cur_, buf, len);
            cur_ += len;
        }
        else
        {
            // FIXME: append partially
        }
    }
    // 返回缓冲区起始地址。
    const char *data() const { return data_; }
    // 返回当前已写入长度。
    int length() const { return static_cast<int>(cur_ - data_); }

    // 返回当前可直接写入的位置。
    char *current() { return cur_; }
    // 返回剩余可用空间。
    int avail() const { return static_cast<int>(end() - cur_); }
    // 手动推进写指针。
    void add(size_t len) { cur_ += len; }

    // 重置缓冲区，写指针重新指向起始位置。
    void reset() { cur_ = data_; }
    // 把缓冲区内容清零，重置写指针。
    void bzero() { memset(data_, 0, sizeof data_); }

    std::string toString() const { return std::string(data_, length()); }

private:
    // 计算缓冲区末尾地址。
    const char *end() const { return data_ + sizeof data_; }

    char data_[SIZE];
    char *cur_; // 写指针，指向当前可写入位置。
};

class LogStream
{
    typedef LogStream self;

public:
    typedef FixedBuffer<kSmallBuffer> FixBuffer;
    // 追加布尔值，true/false 会被写成 1/0。
    self &operator<<(bool v)
    {
        buffer_.append(v ? "1" : "0", 1);
        return *this;
    }
    // 追加短整型，内部转成 int 处理。
    self &operator<<(short);
    // 追加无符号短整型，内部转成 unsigned int 处理。
    self &operator<<(unsigned short);
    // 追加整型。
    self &operator<<(int);
    // 追加无符号整型。
    self &operator<<(unsigned int);
    // 追加 long。
    self &operator<<(long);
    // 追加无符号 long。
    self &operator<<(unsigned long);
    // 追加 long long。
    self &operator<<(long long);
    // 追加无符号 long long。
    self &operator<<(unsigned long long);

    // 追加指针地址。
    self &operator<<(const void *);

    // 追加 float，统一转换成 double 格式化。
    self &operator<<(float v)
    {
        *this << static_cast<double>(v);
        return *this;
    }
    // 追加 double。
    self &operator<<(double);
    // self& operator<<(long double);

    // 追加单个字符。
    self &operator<<(char v)
    {
        buffer_.append(&v, 1);
        return *this;
    }

    // self& operator<<(signed char);
    // self& operator<<(unsigned char);

    // 追加 C 字符串，空指针会写成 (null)。
    self &operator<<(const char *str)
    {
        if (str)
        {
            buffer_.append(str, strlen(str));
        }
        else
        {
            buffer_.append("(null)", 6);
        }
        return *this;
    }

    // 追加无符号字符指针，复用 char* 逻辑。
    self &operator<<(const unsigned char *str)
    {
        return operator<<(reinterpret_cast<const char *>(str));
    }

    // 追加 std::string。
    self &operator<<(const std::string &v)
    {
        buffer_.append(v.c_str(), v.size());
        return *this;
    }

    // 追加另一个缓冲区的内容。
    self &operator<<(const FixBuffer &v)
    {
        *this << v.toString();
        return *this;
    }

    // 直接追加原始字节数组。
    void append(const char *data, int len) { buffer_.append(data, len); }
    // 获取当前缓冲区内容。
    const FixBuffer &buffer() const { return buffer_; }
    // 重置缓冲区，准备下一次写入。
    void resetBuffer() { buffer_.reset(); }

private:
    void staticCheck();
    // 将整数转换成字符串并追加到缓冲区，内部使用了高效的数字转字符串算法。
    template <typename T>
    void formatInteger(T);

    FixBuffer buffer_; // 内部缓冲区，用于存储日志内容。

    static const int kMaxNumericSize = 48; // 数字转换成字符串的最大长度，足够存储 64 位整数。
};

class Fmt // : noncopyable
{
public:
    // 用 printf 风格格式化一个数值到内部小缓冲。
    //example: Fmt fmt("%4.2f", 1.2);
    template <typename T>
    Fmt(const char *fmt, T val);

    // 返回格式化后的字符数据。
    const char *data() const { return buf_; }
    // 返回格式化后的长度。
    int length() const { return length_; }

private:
    char buf_[32];
    int length_;
};

inline LogStream &operator<<(LogStream &s, const Fmt &fmt)
{
    s.append(fmt.data(), fmt.length());
    return s;
}

// Format quantity n in SI units (k, M, G, T, P, E).
// The returned string is atmost 5 characters long.
// Requires n >= 0
std::string formatSI(int64_t n);

// Format quantity n in IEC (binary) units (Ki, Mi, Gi, Ti, Pi, Ei).
// The returned string is atmost 6 characters long.
// Requires n >= 0
std::string formatIEC(int64_t n);

#endif // LOGSTREAM_H