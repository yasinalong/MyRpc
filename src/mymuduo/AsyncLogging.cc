#include "AsyncLogging.h"
#include "LogFile.h"
#include "Timestamp.h"
#include <stdio.h>
#include <assert.h>

// 线程局部变量，记录上次写日志的时间戳，单位为微秒。
thread_local Timestamp t_lastinfileTime;

thread_local FixedBuffer<kSmallBuffer> t_buffer; // 线程局部的日志缓冲区指针，初始为 nullptr，表示还没有分配过 buffer。

AsyncLogging::AsyncLogging(const std::string &basename, off_t rollSize, int flushInterval)
    : flushInterval_(flushInterval),
      running_(false),
      basename_(basename),
      rollSize_(rollSize),
      thread_(std::bind(&AsyncLogging::threadFunc, this), "Logging"),
      currentBuffer_(new Buffer),
      nextBuffer_(new Buffer),
      buffers_()
{
    currentBuffer_->bzero();
    nextBuffer_->bzero();
    buffers_.reserve(16);
    sem_init(&latch_, 0, 0); // 初始化信号量，初始值为 0，表示后台线程未完成初始化。
}

AsyncLogging::~AsyncLogging()
{
    if (running_)
    {
        stop();
    }
    sem_destroy(&latch_);
}
void AsyncLogging::append(const char *logline, int len)
{
    // 线程局部变量 t_buffer 是每个线程独享的日志缓冲区
    // 前台线程写日志时直接写这个 buffer，直到它满了才换一个。
    if (t_buffer.avail() > len)
    {
        t_buffer.append(logline, len);
        if (Timestamp::now().getMicroSecondsSinceEpoch() - t_lastinfileTime.getMicroSecondsSinceEpoch() > flushInterval_ * 1000000)
        {
            flushThreadlocal();
        }
    }
    else
    {
        flushThreadlocal();
        t_buffer.append(logline, len);
    }
}

void AsyncLogging::threadFunc()
{
    assert(running_ == true);
    // signal that the logging thread has started and is ready
    sem_post(&latch_);

    LogFile output(basename_, rollSize_, false);
    BufferPtr newBuffer1(new Buffer);
    BufferPtr newBuffer2(new Buffer);
    newBuffer1->bzero();
    newBuffer2->bzero();
    BufferVector buffersToWrite;
    buffersToWrite.reserve(16);

    while (true)
    {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (buffers_.empty())
            {
                cond_.wait_for(lock, std::chrono::seconds(flushInterval_));
            }

            buffers_.push_back(std::move(currentBuffer_));
            currentBuffer_ = std::move(newBuffer1);
            buffersToWrite.swap(buffers_);
            if (!nextBuffer_)
            {
                nextBuffer_ = std::move(newBuffer2);
            }
        }

        if (!running_)
        {
            // 写入文件
            for (auto &buffer : buffersToWrite)
            {
                output.append(buffer->data(), buffer->length());
            }
            break;
        }

        // 生产者速度过快，堆积了太多 buffer
        // 说明消费者跟不上了，按原逻辑丢弃一部分旧 buffer。
        if (buffersToWrite.size() > 100)
        {
            char buf[256];
            snprintf(buf, sizeof buf, "Dropped log messages at %s, %zd larger buffers\n",
                     Timestamp::now().toString().c_str(),
                     buffersToWrite.size());
            fputs(buf, stderr);
            output.append(buf, static_cast<int>(strlen(buf)));
            buffersToWrite.erase(buffersToWrite.begin() + 2, buffersToWrite.end());
        }

        // 写入文件
        for (auto &buffer : buffersToWrite)
        {
            output.append(buffer->data(), buffer->length());
        }

        if (buffersToWrite.size() > 2)
        {
            buffersToWrite.resize(2); // 只保留两个 buffer，其他的都丢弃掉。
        }
        if (!newBuffer1)
        {
            newBuffer1 = std::move(buffersToWrite.back());
            buffersToWrite.pop_back();
            newBuffer1->reset();
        }
        if (!newBuffer2)
        {
            newBuffer2 = std::move(buffersToWrite.back());
            buffersToWrite.pop_back();
            newBuffer2->reset();
        }
        buffersToWrite.clear();
        output.flush();
    }
    output.flush();
}
// 业务退出应该主动调用 flushThreadLocal
void AsyncLogging::flushThreadlocal()
{
    if (t_buffer.length() > 0)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (currentBuffer_->avail() > t_buffer.length())
        {
            currentBuffer_->append(t_buffer.data(), t_buffer.length());
        }
        else
        {
            buffers_.push_back(std::move(currentBuffer_));
            if (nextBuffer_)
            {
                currentBuffer_ = std::move(nextBuffer_);
            }
            else
            {
                currentBuffer_.reset(new Buffer); // 备用 buffer 不够了，重新分配一个。
            }
            currentBuffer_->append(t_buffer.data(), t_buffer.length());
            cond_.notify_all(); // 通知后台线程有新日志数据可写。
        }
        t_buffer.reset();                    // 清空线程局部 buffer，准备下一轮日志写入。
        t_lastinfileTime = Timestamp::now(); // 更新上次刷新时间戳
    }
}