cmake_minimum_required(VERSION 3.21)
project(GrogarChat VERSION 0.1 LANGUAGES CXX)

# Самостоятельный проект модуля чата (волна 1, AGENT_CHAT): cmake -S client/chat.
# Родительский client/CMakeLists.txt не участвует и не правится.
# Инкремент 1: только логика (кэш + парсер запросов) и тесты; демо и QML-модуль
# Grogar.Chat добавляются следующими коммитами.

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Sql)
qt_standard_project_setup(REQUIRES 6.8)

# Вендоренный md4qt (пин 5.1.3, MIT) — см. third_party/md4qt/VENDOR.md.
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/md4qt/md4qt/parser.h)
    message(FATAL_ERROR
        "md4qt не вендорен: выполни команды копирования из "
        "client/chat/third_party/md4qt/VENDOR.md (tag 5.1.3)")
endif()
add_subdirectory(third_party/md4qt)

add_library(grogar-chat-core STATIC
    src/LocalCache.h
    src/LocalCache.cpp
    src/QueryParser.h
    src/QueryParser.cpp
    src/MarkdownRenderer.h
    src/MarkdownRenderer.cpp
    src/MockFeed.h
    src/MockFeed.cpp
    src/ChatModel.h
    src/ChatModel.cpp
)
target_include_directories(grogar-chat-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(grogar-chat-core PUBLIC Qt6::Core Qt6::Sql grogar-md4qt)

# Тесты: исполняемые файлы на assert + CTest (COMMON: без новых фреймворков).
enable_testing()
foreach(t tst_localcache tst_queryparser tst_markdownrenderer tst_mockfeed tst_chatmodel)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE grogar-chat-core)
    add_test(NAME ${t} COMMAND ${t})
endforeach()

# Путь к фикстурам зашиваем в тест: QFINDTESTDATA тянет QtTest, а он нам не нужен.
target_compile_definitions(tst_mockfeed PRIVATE
    GROGAR_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")