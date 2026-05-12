#ifndef APPENDFILE_H
#define APPENDFILE_H
#include "nocopyable.h"
#include <string>
#include <stdio.h>
// not thread safe
class AppendFile : public nocopyable
{
 public:
  explicit AppendFile(const std::string &filename);

  ~AppendFile();

  void append(const char* logline, size_t len);

  void flush();

  off_t writtenBytes() const { return writtenBytes_; }

 private:

  size_t write(const char* logline, size_t len);

  FILE* fp_;
  char buffer_[64*1024];
  off_t writtenBytes_;
};


#endif// APPENDFILE_H