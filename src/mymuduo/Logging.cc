#include "Logging.h"

#include "Timestamp.h"
#include "CurrentThread.h"

#include <errno.h>
#include <cstdlib>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include <sstream>
#include <atomic>

//线程局部变量，避免多线程环境下的冲突。
__thread char t_errnobuf[512];
__thread char t_time[64];
__thread time_t t_lastSecond;
const char* strerror_tl(int savedErrno)
{
    return strerror_r(savedErrno, t_errnobuf, sizeof(t_errnobuf));
}

Logger::LogLevel initLogLevel()
{
    if (::getenv("LOG_TRACE"))
        return Logger::TRACE;
    else if (::getenv("LOG_DEBUG"))
        return Logger::DEBUG;
    else
        return Logger::INFO;
}
//初始化log级别，默认是INFO，可以通过环境变量控制。
Logger::LogLevel g_logLevel = initLogLevel();

const char* LogLevelName[Logger::NUM_LOG_LEVELS] =
{
    "TRACE ", // 最细粒度的日志，通常用于调试，生产环境不建议启用。
    "DEBUG ", // 调试日志，通常用于开发和测试阶段，生产环境可以选择性启用。
    "INFO  ",  // 一般信息日志，记录程序正常运行的关键信息，生产环境建议启用。
    "WARN  ",  // 警告日志，记录可能的问题或异常情况，但不影响程序继续运行，生产环境建议启用。
    "ERROR ", // 错误日志，记录程序运行时发生的错误，可能会导致功能异常，生产环境建议启用。
    "FATAL ", // 致命日志，记录严重错误，通常会导致程序崩溃或无法继续运行，生产环境建议启用。
};

class T
{
 public:
  T(const char* str, unsigned len)
    :str_(str),
     len_(len)
  {

  }

  const char* str_;
  const unsigned len_;
};

inline LogStream& operator<<(LogStream& s, T v)
{
  s.append(v.str_, v.len_);
  return s;
}

inline LogStream& operator<<(LogStream& s, const Logger::SourceFile& v)
{
  s.append(v.data_, v.size_);
  return s;
}


void defaultOutput(const char* msg, int len)
{
  // 默认输出到 stdout，供没有自定义输出时使用。
  size_t n = fwrite(msg, 1, len, stdout);
  //FIXME check n
  (void)n;
}

void defaultFlush()
{
  // 默认刷新 stdout，保证致命日志可以尽快可见。
    fflush(stdout);
}

std::atomic<Logger::OutputFunc> g_output(defaultOutput);
std::atomic<Logger::FlushFunc> g_flush(defaultFlush);


Logger::Impl::Impl(LogLevel level, int old_errno, const SourceFile& file, int line)
    : time_(Timestamp::now()),
      stream_(),
      level_(level),
      line_(line),
      basename_(file)
{
    // 格式化时间到内部缓存，避免每次输出日志都调用系统函数获取时间。
    formatTime();
    // 记录线程ID，便于多线程环境下日志的关联。这里留白
    stream_ << T(CurrentThread::tidString(),
                 static_cast<unsigned>(CurrentThread::tidStringLength()));
    // 记录日志级别，便于日志过滤和分析。
    stream_ << T(LogLevelName[level], 6);
    if (old_errno != 0)
    {
        stream_ << strerror_tl(old_errno) << " (errno=" << old_errno << ") ";
    }
}

void Logger::Impl::formatTime()
{
    int64_t microSecondsSinceEpoch = time_.getMicroSecondsSinceEpoch();//获得时间戳的微秒数
    time_t seconds = microSecondsSinceEpoch / 1000000;//获得秒数部分
    int microseconds = static_cast<int>(
        microSecondsSinceEpoch % 1000000);//获得微秒数部分
    if(seconds != t_lastSecond)
    {
      t_lastSecond = seconds;
      struct tm tm_time;
      ::gmtime_r(&seconds, &tm_time);//把秒数转换成 tm 结构体，使用线程安全的 gmtime_r 函数。
      snprintf(t_time, sizeof(t_time), "%4d%02d%02d %02d:%02d:%02d",
        tm_time.tm_year + 1900, tm_time.tm_mon + 1, tm_time.tm_mday,
        tm_time.tm_hour, tm_time.tm_min, tm_time.tm_sec);
    }
    // 只缓存秒级的日期时间；微秒必须每条日志都重新写入。
    // 否则同一秒内所有日志都会被错误地标记为相同时刻。
    char* p = t_time + 17;
    p[0]= '.';
    p[1] = static_cast<char>(microseconds / 100000 + '0');
    p[2] = static_cast<char>(microseconds / 10000 % 10 + '0');
    p[3] = static_cast<char>(microseconds / 1000 % 10 + '0');
    p[4] = static_cast<char>(microseconds / 100 % 10 + '0');
    p[5] = static_cast<char>(microseconds / 10 % 10 + '0');
    p[6] = static_cast<char>(microseconds % 10 + '0');
    p[7] = 'Z';
    p[8] = ' ';
    stream_ << T(t_time, 17 + 9); // 包含微秒部分和 'Z' 字符。
}

void Logger::Impl::finish()
{
    // 在日志尾部追加文件名和行号，形成完整的一条日志。
    stream_ << " - " << basename_ << ':' << line_ << '\n';
}

Logger::Logger(SourceFile file, int line)
    : impl_(INFO, 0, file, line)
{
    // 默认构造 INFO 日志。
}

Logger::Logger(SourceFile file, int line, LogLevel level, const char* func)
  : impl_(level, 0, file, line)
{
  // 记录函数名，便于定位 TRACE/DEBUG 调用点。
  impl_.stream_ << func << ' ';
}

Logger::Logger(SourceFile file, int line, LogLevel level)
  : impl_(level, 0, file, line)
{
  // 构造指定级别日志。
}

Logger::Logger(SourceFile file, int line, bool toAbort)
  : impl_(toAbort?FATAL:ERROR, errno, file, line)
{
  // 构造错误或致命日志，并保存 errno。
}


Logger::~Logger()
{
  // 析构时统一输出，保证流式写法在对象生命周期结束时落地。
  impl_.finish();
  const LogStream::FixBuffer& buf(stream().buffer());
  Logger::OutputFunc output = g_output.load(std::memory_order_relaxed);
  output(buf.data(), buf.length());
  if (impl_.level_ == FATAL)
  {
    Logger::FlushFunc flush = g_flush.load(std::memory_order_relaxed);
    flush();
    abort();
  }
}

void Logger::setLogLevel(Logger::LogLevel level)
{
  // 修改全局日志级别。
  g_logLevel = level;
}

void Logger::setOutput(OutputFunc out)
{
  // 绑定新的输出函数。
  g_output.store(out, std::memory_order_relaxed);
}

void Logger::setFlush(FlushFunc flush)
{
  // 绑定新的 flush 函数。
  g_flush.store(flush, std::memory_order_relaxed);
}
