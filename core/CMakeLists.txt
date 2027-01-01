cmake_minimum_required(VERSION 3.21)
project(grogar-core VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(GROGAR_CORE_TESTS "Тесты grogar-core (CTest)" ON)

# Системные зависимости (AGENT_CORE): sqlite3 + libargon2.
# Тип сборки/санитайзеры приходят из build-скриптов (infra).
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(ARGON2 REQUIRED IMPORTED_TARGET libargon2)

# schema.sql — единственный источник схемы; встраивается в библиотеку строкой.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/schema.sql GROGAR_SCHEMA_SQL)
configure_file(src/schema_sql.cpp.in
               ${CMAKE_CURRENT_BINARY_DIR}/schema_sql.cpp @ONLY)

add_library(grogar-core STATIC
    src/db.cpp
    src/perms.cpp
    src/schema.cpp
    src/acl.cpp
    src/audit.cpp
    src/auth.cpp
    src/crypto.cpp
    src/roles.cpp
    src/invites.cpp
    src/channels.cpp
    src/events.cpp
    src/messages.cpp
    src/readstate.cpp
    src/presence.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/schema_sql.cpp
)
target_include_directories(grogar-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(grogar-core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
# nlohmann/json — вендоренный single-header; ядро пока пишет плоский JSON вручную.
target_include_directories(grogar-core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party)
target_link_libraries(grogar-core PUBLIC
    PkgConfig::SQLITE3
    PkgConfig::ARGON2
    Threads::Threads
)

if(GROGAR_CORE_TESTS)
    enable_testing()

    add_executable(test_schema test/test_schema.cpp)
    target_link_libraries(test_schema PRIVATE grogar-core)
    foreach(case fresh_tables idempotent pragmas meta bootstrap
                 constraints fk tx_nested version_guard)
        add_test(NAME schema.${case} COMMAND test_schema ${case})
    endforeach()

    # Компиляция всех публичных заголовков (замороженный API).
    add_executable(headers_smoke test/headers_smoke.cpp)
    target_link_libraries(headers_smoke PRIVATE grogar-core)
    add_test(NAME headers.compile COMMAND headers_smoke)

    add_executable(test_acl test/test_acl.cpp)
    target_link_libraries(test_acl PRIVATE grogar-core)
    foreach(case pure_chess pure_deny_wins pure_everyone_first pure_deep_override
                 pure_owner db_member_filter db_global_union db_deep_override
                 db_owner_bypass require_perm_error)
        add_test(NAME acl.${case} COMMAND test_acl ${case})
    endforeach()

    add_executable(test_auth test/test_auth.cpp)
    target_link_libraries(test_auth PRIVATE grogar-core)
    foreach(case sha256_vectors create_validate login_flow login_failures
                 sessions_logout change_password reset_password ban_unban
                 owner_token delete_account)
        add_test(NAME auth.${case} COMMAND test_auth ${case})
    endforeach()

    add_executable(test_roles test/test_roles.cpp)
    target_link_libraries(test_roles PRIVATE grogar-core)
    foreach(case create_ceiling create_parent_scope edit_scope edit_ceiling
                 system_immutable remove_reparent move_rules assign_scope
                 exclusive_group sticky_self owner_role_protected subtree_helper)
        add_test(NAME roles.${case} COMMAND test_roles ${case})
    endforeach()

    add_executable(test_invites test/test_invites.cpp)
    target_link_libraries(test_invites PRIVATE grogar-core)
    foreach(case create_redeem_limit redeem_validation create_perms revoke_perms
                 revoke_kick revoke_ban ban_by_invite revoke_all_by_user)
        add_test(NAME invites.${case} COMMAND test_invites ${case})
    endforeach()

    add_executable(test_channels test/test_channels.cpp)
    target_link_libraries(test_channels PRIVATE grogar-core)
    foreach(case create_tree depth_limit manage_perms move_rules
                 remove_rules acl_bits acl_effect reads)
        add_test(NAME channels.${case} COMMAND test_channels ${case})
    endforeach()

    add_executable(test_events test/test_events.cpp)
    target_link_libraries(test_events PRIVATE grogar-core)
    foreach(case append_read cursor_gap empty_journal ahead_cursor tx_atomicity)
        add_test(NAME events.${case} COMMAND test_events ${case})
    endforeach()

    add_executable(test_messages test/test_messages.cpp)
    target_link_libraries(test_messages PRIVATE grogar-core)
    foreach(case send_nonce send_validation parents_graph edit_rules tombstone
                 delete_any_perm history_page history_budget reactions pins)
        add_test(NAME messages.${case} COMMAND test_messages ${case})
    endforeach()

    add_executable(test_readstate test/test_readstate.cpp)
    target_link_libraries(test_readstate PRIVATE grogar-core)
    foreach(case mark_read_monotonic mark_all_subtree muted_mentions unread_count)
        add_test(NAME readstate.${case} COMMAND test_readstate ${case})
    endforeach()

    add_executable(test_presence test/test_presence.cpp)
    target_link_libraries(test_presence PRIVATE grogar-core)
    foreach(case invisible offline_erase multi)
        add_test(NAME presence.${case} COMMAND test_presence ${case})
    endforeach()
endif()