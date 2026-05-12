#ifndef TIMESTAMP_H
#define TIMESTAMP_H
#include <stdint.h>
#include <string>

const int kMicroSecondsPerSecond = 1000 * 1000;
const int kMicroSecondsPerMilliSecond = 1000;

class Timestamp
{
public:
    Timestamp();
    Timestamp(int64_t microSecondsSinceEpoch);
    int64_t getMicroSecondsSinceEpoch() const;
    std::string toString() const;
    static Timestamp now();
private: 
    int64_t microSecondsSinceEpoch_;
};
#endif // TIMESTAMP_H