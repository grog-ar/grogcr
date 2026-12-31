// Тесты ролей: анти-эскалация §8.3, механики §8.4 (коммит 3).
#include "grogar/roles.h"
#include "grogar/acl.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <map>
using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

// Фикстура: 1 owner; 2 admin (роль 10 «admins»: MANAGE_ROLES|ASSIGN_ROLES|SEND|VIEW);
// 3 plain; 4 target. Дерево: owner(2) → 10 → 11 → 12; 13 «foreign» под owner.
struct Fix {
    TempDbFiles tmp;
    Result<Db> db;
    RolesService roles;
    Fix() : tmp(tempDbPath()), db(Db::open(tmp.path)),
            roles(db.value(), [] { return TimeMs(1000); }) {
        CHECK_OK(db);
        CHECK_OK(initialize(db.value()));
        CHECK_OK(db.value().exec(
            "INSERT INTO accounts(id,login,pw_hash,nickname,is_owner,created_at)"
            " VALUES (1,'owner','x','O',1,0),(2,'admin','x','A',0,0),"
            "        (3,'plain','x','P',0,0),(4,'target','x','T',0,0);"
            "INSERT INTO roles(id,parent_id,position,name,global_perms,flags)"
            " VALUES (10,2,0,'admins',3145733,0),(11,10,0,'mods',0,0),"
            "        (12,11,0,'helpers',0,0),(13,2,1,'foreign',0,0);"
            "INSERT INTO account_roles(account_id,role_id,at) VALUES (2,10,0);"));
    }
};

static void case_create_ceiling() {
    Fix f;
    auto bad = f.roles.create(2, 10, "escalated", MANAGE_SERVER);
    CHECK(!bad.ok());
    CHECK(bad.error().code == ErrorCode::Forbidden);
    CHECK(bad.error().perm == "MANAGE_ROLES");
    CHECK_OK(f.roles.create(2, 10, "sub", SEND | VIEW));
    CHECK(f.roles.create(3, 10, "x", 0).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.create(1, std::nullopt, "s", 0, RoleSystem).error().code
          == ErrorCode::InvalidArgument);
    CHECK_OK(f.roles.create(1, std::nullopt, "root-role", kAllPerms));
}

static void case_create_parent_scope() {
    Fix f;
    CHECK_OK(f.roles.create(2, 10, "under-own", 0));
    CHECK_OK(f.roles.create(2, 11, "under-desc", 0));
    CHECK(f.roles.create(2, 13, "foreign-parent", 0).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.create(2, std::nullopt, "root", 0).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.create(2, 999, "missing", 0).error().code == ErrorCode::NotFound);
}

static void case_edit_scope() {
    Fix f;
    RolePatch p;
    p.name = "renamed";
    CHECK(f.roles.edit(2, 10, p).error().code == ErrorCode::Forbidden); // себя нельзя
    CHECK(f.roles.edit(2, 2, p).error().code == ErrorCode::Forbidden);  // предка нельзя
    CHECK(f.roles.edit(2, 13, p).error().code == ErrorCode::Forbidden); // чужая ветка
    CHECK_OK(f.roles.edit(2, 11, p));
    auto r = f.roles.role(11); CHECK_OK(r);
    CHECK(r.value().name == "renamed");
}

static void case_edit_ceiling() {
    Fix f;
    RolePatch p;
    p.globalPerms = MANAGE_SERVER;
    auto bad = f.roles.edit(2, 11, p);
    CHECK(!bad.ok());
    CHECK(bad.error().perm == "MANAGE_ROLES");
    p.globalPerms = SEND;
    CHECK_OK(f.roles.edit(2, 11, p));
    auto r = f.roles.role(11); CHECK_OK(r);
    CHECK(r.value().globalPerms == SEND);
}

static void case_system_immutable() {
    Fix f;
    RolePatch name;
    name.name = "hacked";
    CHECK(f.roles.edit(2, kEveryoneRoleId, name).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.edit(1, kEveryoneRoleId, name).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.edit(1, kOwnerRoleId, name).error().code == ErrorCode::Forbidden);
    RolePatch perms;
    perms.globalPerms = VIEW | SEND;
    CHECK_OK(f.roles.edit(1, kEveryoneRoleId, perms));
    auto g = globalPermsOf(f.db.value(), 3); CHECK_OK(g);
    CHECK(g.value() == (VIEW | SEND));
    RolePatch both;
    both.globalPerms = VIEW;
    both.name = "x";
    CHECK(f.roles.edit(1, kEveryoneRoleId, both).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.remove(1, kEveryoneRoleId).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.remove(1, kOwnerRoleId).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.move(1, kOwnerRoleId, 10).error().code == ErrorCode::Forbidden);
}

static void case_remove_reparent() {
    Fix f;
    CHECK_OK(f.db.value().exec(
        "INSERT INTO account_roles(account_id,role_id,at) VALUES (4,11,0);"
        "INSERT INTO invites(id,code_hash,created_by) VALUES (1,'h',1);"
        "INSERT INTO invite_roles(invite_id,role_id) VALUES (1,11);"
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits) VALUES (1,11,1,0);"));
    CHECK_OK(f.roles.remove(2, 11));
    auto r = f.roles.role(12); CHECK_OK(r);
    CHECK(r.value().parentId && *r.value().parentId == 10);
    auto st = f.db.value().prepare(
        "SELECT (SELECT COUNT(*) FROM account_roles WHERE role_id=11)+"
        "       (SELECT COUNT(*) FROM invite_roles WHERE role_id=11)+"
        "       (SELECT COUNT(*) FROM node_acl WHERE role_id=11)");
    CHECK_OK(st);
    auto row = st.value().step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colInt(0) == 0);
}

static void case_move_rules() {
    Fix f;
    CHECK(f.roles.move(2, 11, 12).error().code == ErrorCode::Conflict);
    CHECK(f.roles.move(2, 11, 11).error().code == ErrorCode::Conflict);
    CHECK(f.roles.move(2, 12, 13).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.move(2, 12, std::nullopt).error().code == ErrorCode::Forbidden);
    CHECK_OK(f.roles.move(2, 12, 10));
    auto r = f.roles.role(12); CHECK_OK(r);
    CHECK(r.value().parentId && *r.value().parentId == 10);
    CHECK_OK(f.roles.move(1, 13, std::nullopt));
    r = f.roles.role(13); CHECK_OK(r);
    CHECK(!r.value().parentId);
}

static void case_assign_scope() {
    Fix f;
    CHECK_OK(f.roles.assign(2, 11, 4));
    CHECK(f.roles.assign(2, 13, 4).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.assign(2, kEveryoneRoleId, 4).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.assign(2, kOwnerRoleId, 4).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.assign(3, 11, 4).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.assign(2, 11, 999).error().code == ErrorCode::NotFound);
    auto ar = f.roles.accountRoles(4); CHECK_OK(ar);
    CHECK(ar.value().size() == 1);
    CHECK(ar.value()[0].id == 11);
    CHECK_OK(f.roles.assign(2, 11, 4)); // идемпотентно
    ar = f.roles.accountRoles(4); CHECK_OK(ar);
    CHECK(ar.value().size() == 1);
}

static void case_exclusive_group() {
    Fix f;
    auto a = f.roles.create(1, 2, "g1", 0, 0, "grp"); CHECK_OK(a);
    auto b = f.roles.create(1, 2, "g2", 0, 0, "grp"); CHECK_OK(b);
    CHECK_OK(f.roles.assign(1, a.value(), 4));
    CHECK(f.roles.assign(1, b.value(), 4).error().code == ErrorCode::Conflict);
    CHECK_OK(f.roles.unassign(1, a.value(), 4));
    CHECK_OK(f.roles.assign(1, b.value(), 4));
    auto c = f.roles.create(1, 2, "g3", 0, RoleSelfAssignable, "grp"); CHECK_OK(c);
    CHECK(f.roles.selfAssign(4, c.value()).error().code == ErrorCode::Conflict);
}

static void case_sticky_self() {
    Fix f;
    auto sticky = f.roles.create(1, 2, "bannedfromchess", 0, RoleSticky); CHECK_OK(sticky);
    CHECK_OK(f.roles.assign(1, sticky.value(), 4));
    CHECK(f.roles.selfUnassign(4, sticky.value()).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.unassign(4, sticky.value(), 4).error().code == ErrorCode::Forbidden);
    CHECK_OK(f.roles.unassign(1, sticky.value(), 4));
    auto sa = f.roles.create(1, 2, "chess_member", 0, RoleSelfAssignable); CHECK_OK(sa);
    CHECK_OK(f.roles.selfAssign(3, sa.value()));
    CHECK(f.roles.selfAssign(3, 11).error().code == ErrorCode::Forbidden);
    CHECK_OK(f.roles.selfUnassign(3, sa.value()));
    CHECK(f.roles.selfUnassign(3, sa.value()).error().code == ErrorCode::NotFound);
    CHECK_OK(f.roles.assign(1, 11, 4));
    CHECK_OK(f.roles.unassign(4, 11, 4)); // не sticky — сам снять может
}

static void case_owner_role_protected() {
    Fix f;
    CHECK_OK(f.db.value().exec(
        "INSERT INTO account_roles(account_id,role_id,at) VALUES (1,2,0);"));
    CHECK(f.roles.unassign(1, kOwnerRoleId, 1).error().code == ErrorCode::Forbidden);
    CHECK(f.roles.unassign(2, kOwnerRoleId, 1).error().code == ErrorCode::Forbidden);
}

static void case_subtree_helper() {
    Fix f;
    auto t = f.roles.inManagedSubtree(2, 11); CHECK_OK(t); CHECK(t.value());
    t = f.roles.inManagedSubtree(2, 12); CHECK_OK(t); CHECK(t.value());
    t = f.roles.inManagedSubtree(2, 10); CHECK_OK(t); CHECK(!t.value());
    t = f.roles.inManagedSubtree(2, 13); CHECK_OK(t); CHECK(!t.value());
    t = f.roles.inManagedSubtree(2, 2);  CHECK_OK(t); CHECK(!t.value());
    t = f.roles.inManagedSubtree(1, 13); CHECK_OK(t); CHECK(t.value());
    t = f.roles.inManagedSubtree(1, 1);  CHECK_OK(t); CHECK(t.value());
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"create_ceiling", case_create_ceiling},
        {"create_parent_scope", case_create_parent_scope},
        {"edit_scope", case_edit_scope},
        {"edit_ceiling", case_edit_ceiling},
        {"system_immutable", case_system_immutable},
        {"remove_reparent", case_remove_reparent},
        {"move_rules", case_move_rules},
        {"assign_scope", case_assign_scope},
        {"exclusive_group", case_exclusive_group},
        {"sticky_self", case_sticky_self},
        {"owner_role_protected", case_owner_role_protected},
        {"subtree_helper", case_subtree_helper},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_roles <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}