cmake_minimum_required(VERSION 3.10)
project(mymuduo)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(MYMUDUO_OPT_LEVEL "2" CACHE STRING "Optimization level (0, 1, 2, 3)")
set_property(CACHE MYMUDUO_OPT_LEVEL PROPERTY STRINGS 0 1 2 3)

if (NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -g -O0")
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O${MYMUDUO_OPT_LEVEL} -DNDEBUG")

include_directories(${PROJECT_SOURCE_DIR}/include)
include_directories(${PROJECT_SOURCE_DIR}/include/Log)

set(SRC_LIST
	Acceptor.cc
	AppendFile.cc
	AsyncLogging.cc
	Buffer.cc
	Channel.cc
	Connector.cc
	CurrentThread.cc
	DefaultPoller.cc
	EpollPoller.cc
	EventLoop.cc
	EventLoopThread.cc
	EventLoopThreadPool.cc
	InetAddress.cc
	LogFile.cc
	LogStream.cc
	Logging.cc
	Poller.cc
	Socket.cc
	TcpClient.cc
	TcpConnection.cc
	TcpConnectionPool.cc
	TcpServer.cc
	Thread.cc
	TimerQueue.cc
	Timestamp.cc)

add_library(mymuduo SHARED ${SRC_LIST})
