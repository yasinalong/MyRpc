#ifndef LOGGING_H
#define LOGGING_H

#include <cstring>

#include "LogStream.h"
#include "Timestamp.h"

#define LOG_TRACE if (Logger::logLevel() <= Logger::TRACE) \
  Logger(__FILE__, __LINE__, Logger::TRACE, __func__).stream()
#define LOG_DEBUG if (Logger::logLevel() <= Logger::DEBUG) \
  Logger(__FILE__, __LINE__, Logger::DEBUG, __func__).stream()
#define LOG_INFO if (Logger::logLevel() <= Ljogger::INFO) \
  Logger(__FILE__, __LINE__).stream()
#define LOG_WARN if (Logger::logLevel() <= Logger::WARN) \
  Logger(__FILE__, __LINE__, Logger::WARN).stream()
#define LOG_ERROR if (Logger::logLevel() <= Logger::ERROR) \
  Logger(__FILE__, __LINE__, Logger::ERROR).stream()
#define LOG_FATAL Logger(__FILE__, __LINE__, Logger::FATAL).stream()
#define LOG_SYSERR Logger(__FILE__, __LINE__, false).stream()
#define LOG_SYSFATAL Logger(__FILE__, __LINE__, true).stream()


class Logger
{
public:
    enum LogLevel
    {
        TRACE,          // 最细粒度的日志，通常用于调试，生产环境不建议启用。
        DEBUG,          // 调试日志，通常用于开发和测试阶段，生产环境可以选择性启用。
        INFO,           // 一般信息日志，记录程序正常运行的关键信息，生产环境建议启用。
        WARN,           // 警告日志，记录可能的问题或异常情况，但不影响程序继续运行，生产环境建议启用。
        ERROR,          // 错误日志，记录程序运行时发生的错误，可能会导致功能异常，生产环境建议启用。
        FATAL,          // 致命日志，记录严重错误，通常会导致程序崩溃或无法继续运行，生产环境建议启用。
        NUM_LOG_LEVELS, // 日志级别数量。
    };
    // 获得文件的名字
    class SourceFile
    {
    public:
        template <int N>
        SourceFile(const char (&arr)[N])
            : data_(arr),
              size_(N - 1)
        {
            const char *slash = strrchr(data_, '/'); // builtin function
            if (slash)
            {
                data_ = slash + 1;
                size_ -= static_cast<int>(data_ - arr);
            }
        }

        explicit SourceFile(const char *filename)
            : data_(filename)
        {
            const char *slash = strrchr(filename, '/');
            if (slash)
            {
                data_ = slash + 1;
            }
            size_ = static_cast<int>(strlen(data_));
        }

        const char *data_; // 文件名字符串指针
        int size_;         // 文件名字符串长度
    };
    // 创建普通日志对象，默认使用 INFO 级别。
    Logger(SourceFile file, int line);
    // 创建指定级别的日志对象。
    Logger(SourceFile file, int line, LogLevel level);
    // 创建带函数名信息的日志对象，常用于 TRACE 和 DEBUG。
    Logger(SourceFile file, int line, LogLevel level, const char *func);
    // 创建错误或致命日志对象，必要时会附带 errno 信息。
    Logger(SourceFile file, int line, bool toAbort);
    // 析构时把日志内容真正输出到目标输出函数。
    ~Logger();

    // 返回日志内容拼接流，供宏继续追加字段。
    LogStream &stream() { return impl_.stream_; }
    //获得全局日志级别 
    static LogLevel logLevel();
    //设置全局日志级别
    static void setLogLevel(LogLevel level);

    typedef void (*OutputFunc)(const char *msg, int len);
    typedef void (*FlushFunc)();
    // 设置日志输出函数，默认为 outputToStdout。
    static void setOutput(OutputFunc);
    // 设置日志 flush 函数，默认为 flushToStdout。
    static void setFlush(FlushFunc);
    class Impl
    {
    public:
        typedef Logger::LogLevel LogLevel;
        // 初始化一条日志的内部状态，并写入时间、线程号和级别。
        Impl(LogLevel level, int old_errno, const SourceFile &file, int line);
        // 格式化日志时间到内部缓存。
        void formatTime();
        // 追加日志尾部信息，例如文件名和行号。
        void finish();

        Timestamp time_;      // 时间
        LogStream stream_;    // 日志内容拼接流
        LogLevel level_;      // 日志级别
        int line_;            // 日志行号
        SourceFile basename_; // 日志文件名
    };
    Impl impl_;
};
// 定义全局日志级别变量，默认为 INFO。
extern Logger::LogLevel g_logLevel;

inline Logger::LogLevel Logger::logLevel()
{
    return g_logLevel;
}

const char* strerror_tl(int savedErrno);



#define CHECK_NOTNULL(val) \
  CheckNotNull(__FILE__, __LINE__, "'" #val "' Must be non NULL", (val))

template <typename T>
T* CheckNotNull(Logger::SourceFile file, int line, const char *names, T* ptr)
{
  if (ptr == NULL)
  {
   Logger(file, line, Logger::FATAL).stream() << names;
  }
  return ptr;
}

#endif // LOGGING_H