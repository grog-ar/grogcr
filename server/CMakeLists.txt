cmake_minimum_required(VERSION 3.21)
project(GrogarServer VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# libdatachannel собирается из исходников слоем Dockerfile (см. README).
# Статический таргет: бинарник сервера переносится из контейнера в WSL без .so.
# OpenSSL нужен до LibDataChannel: её экспортированные таргеты линкуют OpenSSL::SSL/Crypto.
find_package(OpenSSL REQUIRED)
find_package(LibDataChannel REQUIRED)
find_package(Threads REQUIRED)

add_executable(GrogarServer
    main.cpp
    EchoSession.h
    EchoSession.cpp
    GopCache.h
    GopCache.cpp
    MediaStats.h
    RetireQueue.h
    RetireQueue.cpp
    Rtp.h
    Rtp.cpp
)
# nlohmann/json — вендоренный single-header (third_party/nlohmann/json.hpp).
target_include_directories(GrogarServer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)

# При BUILD_SHARED_LIBS=OFF v0.25.0 экспортирует статику под именем без суффикса Static.
target_link_libraries(GrogarServer PRIVATE
    LibDataChannel::LibDataChannel
    Threads::Threads
)

# --- Юнит-тесты (assert + CTest, без внешних фреймворков) ---
# Таргеты тестов не линкуют libdatachannel: проверяется чистая логика.
enable_testing()

add_executable(test_json_depth test/test_json_depth.cpp JsonGuard.h)
target_include_directories(test_json_depth PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)
add_test(NAME json_depth COMMAND test_json_depth)

add_executable(test_rtp test/test_rtp.cpp Rtp.h Rtp.cpp)
add_test(NAME rtp COMMAND test_rtp)

add_executable(test_gopcache test/test_gopcache.cpp GopCache.h GopCache.cpp)
add_test(NAME gopcache COMMAND test_gopcache)

add_executable(test_media_stats test/test_media_stats.cpp MediaStats.h)
add_test(NAME media_stats COMMAND test_media_stats)