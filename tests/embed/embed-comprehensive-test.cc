#include <quadrate/llvmgen/lib_paths.h>
#include <quadrate/qd/qd.h>
#include <filesystem>
#include <fstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <math.h>
#include <unistd.h>

static int g_tests_passed = 0;
static int g_tests_failed = 0;

static void check(const char* name, bool condition) {
	if (condition) {
		g_tests_passed++;
	} else {
		g_tests_failed++;
		printf("  FAIL: %s\n", name);
	}
}

int native_add(qd_context* ctx, void*) {
	int64_t b, a;
	qd_pop_i(ctx, &b);
	qd_pop_i(ctx, &a);
	return qd_push_i(ctx, a + b);
}

int native_hypot(qd_context* ctx, void*) {
	double y, x;
	qd_pop_f(ctx, &y);
	qd_pop_f(ctx, &x);
	return qd_push_f(ctx, sqrt(x * x + y * y));
}

int native_strlen(qd_context* ctx, void*) {
	char buf[4096];
	qd_pop_s(ctx, buf, sizeof(buf));
	return qd_push_i(ctx, static_cast<int64_t>(strlen(buf)));
}

struct Config {
	const char* prefix;
	int multiplier;
};

int native_get_prefix(qd_context* ctx, void* userdata) {
	Config* cfg = static_cast<Config*>(userdata);
	return qd_push_s(ctx, cfg->prefix);
}

int native_scale(qd_context* ctx, void* userdata) {
	Config* cfg = static_cast<Config*>(userdata);
	int64_t x;
	qd_pop_i(ctx, &x);
	return qd_push_i(ctx, x * cfg->multiplier);
}

int native_origin(qd_context* ctx, void*) {
	qd_push_f(ctx, 1.0);
	qd_push_f(ctx, 2.0);
	return qd_push_f(ctx, 3.0);
}

int native_concat(qd_context* ctx, void*) {
	char a_buf[256], b_buf[256];
	qd_pop_s(ctx, b_buf, sizeof(b_buf));
	qd_pop_s(ctx, a_buf, sizeof(a_buf));

	char result[512];
	snprintf(result, sizeof(result), "%s%s", a_buf, b_buf);

	return qd_push_s(ctx, result);
}

void test_native_with_inputs(qd_context* ctx) {
	printf("--- Native functions with input parameters ---\n");

	qd_module* math = qd_get_module(ctx, "mymath");
	qd_register_function(math, "add", "(a:i64 b:i64 -- sum:i64)", native_add, NULL);
	qd_register_function(math, "hypot", "(x:f64 y:f64 -- dist:f64)", native_hypot, NULL);
	qd_register_function(math, "strlen", "(s:str -- len:i64)", native_strlen, NULL);
	qd_build(math);

	qd_module* t1 = qd_get_module(ctx, "t1");
	qd_add_script(t1,
		"use mymath\n"
		"fn test_add( -- ) {\n"
		"    10 20 mymath::add print nl\n"
		"}\n"
		"fn test_hypot( -- ) {\n"
		"    3.0 4.0 mymath::hypot print nl\n"
		"}\n"
		"fn test_strlen( -- ) {\n"
		"    \"hello\" mymath::strlen print nl\n"
		"}\n"
	);
	qd_build(t1);
	check("t1 compiled", qd_is_compiled(t1));

	qd_execute(ctx, "t1::test_add");
	qd_execute(ctx, "t1::test_hypot");
	qd_execute(ctx, "t1::test_strlen");
}

void test_userdata() {
	printf("--- Userdata passing ---\n");

	qd_context* ctx = qd_create_context(1024);
	Config cfg = {"[LOG] ", 10};

	qd_module* config_mod = qd_get_module(ctx, "config");
	qd_register_function(config_mod, "prefix", "( -- s:str)", native_get_prefix, &cfg);
	qd_register_function(config_mod, "scale", "(x:i64 -- result:i64)", native_scale, &cfg);
	qd_build(config_mod);

	qd_module* t2 = qd_get_module(ctx, "t2");
	qd_add_script(t2,
		"use config\n"
		"fn test_prefix( -- ) {\n"
		"    config::prefix print nl\n"
		"}\n"
		"fn test_scale( -- ) {\n"
		"    5 config::scale print nl\n"
		"}\n"
	);
	qd_build(t2);
	check("t2 compiled", qd_is_compiled(t2));

	qd_execute(ctx, "t2::test_prefix");
	qd_execute(ctx, "t2::test_scale");

	qd_free_context(ctx);
}

void test_multiple_returns() {
	printf("--- Multiple return values ---\n");

	qd_context* ctx = qd_create_context(1024);

	qd_module* geo = qd_get_module(ctx, "geo");
	qd_register_function(geo, "origin", "( -- x:f64 y:f64 z:f64)", native_origin, NULL);
	qd_build(geo);

	qd_module* t3 = qd_get_module(ctx, "t3");
	qd_add_script(t3,
		"use geo\n"
		"fn test_origin( -- ) {\n"
		"    geo::origin\n"
		"    \"z=\" print print nl\n"
		"    \"y=\" print print nl\n"
		"    \"x=\" print print nl\n"
		"}\n"
	);
	qd_build(t3);
	check("t3 compiled", qd_is_compiled(t3));

	qd_execute(ctx, "t3::test_origin");

	qd_free_context(ctx);
}

void test_string_roundtrip() {
	printf("--- String passing ---\n");

	qd_context* ctx = qd_create_context(1024);

	qd_module* strmod = qd_get_module(ctx, "mystr");
	qd_register_function(strmod, "concat", "(a:str b:str -- result:str)", native_concat, NULL);
	qd_build(strmod);

	qd_module* t4 = qd_get_module(ctx, "t4");
	qd_add_script(t4,
		"use mystr\n"
		"fn test_concat( -- ) {\n"
		"    \"Hello, \" \"World!\" mystr::concat print nl\n"
		"}\n"
	);
	qd_build(t4);
	check("t4 compiled", qd_is_compiled(t4));

	qd_execute(ctx, "t4::test_concat");

	qd_free_context(ctx);
}

void test_native_only_module() {
	printf("--- Native-only module ---\n");

	qd_context* ctx = qd_create_context(1024);

	qd_module* hw = qd_get_module(ctx, "hw");
	qd_register_function(hw, "answer", "( -- v:i64)", [](qd_context* c, void*) -> int {
		return qd_push_i(c, 42);
	}, NULL);
	qd_register_function(hw, "pi", "( -- v:f64)", [](qd_context* c, void*) -> int {
		return qd_push_f(c, 3.14159);
	}, NULL);

	qd_module* t5 = qd_get_module(ctx, "t5");
	qd_add_script(t5,
		"use hw\n"
		"fn run( -- ) {\n"
		"    hw::answer print nl\n"
		"    hw::pi print nl\n"
		"}\n"
	);
	qd_build(t5);
	check("t5 compiled", qd_is_compiled(t5));

	qd_execute(ctx, "t5::run");

	qd_free_context(ctx);
}

void test_mixed_native_and_script() {
	printf("--- Native + Quadrate cooperating modules ---\n");

	qd_context* ctx = qd_create_context(1024);

	qd_module* base = qd_get_module(ctx, "base");
	qd_register_function(base, "value", "( -- v:i64)", [](qd_context* c, void*) -> int {
		return qd_push_i(c, 100);
	}, NULL);
	qd_build(base);

	qd_module* mix = qd_get_module(ctx, "mix");
	qd_add_script(mix,
		"use base\n"
		"fn doubled( -- result:i64) { base::value 2 * }\n"
	);
	qd_build(mix);
	check("mix compiled", qd_is_compiled(mix));

	qd_execute(ctx, "mix::doubled print nl");

	qd_free_context(ctx);
}

void test_cross_module_typed_stdlib() {
	printf("--- Cross-module typed native + stdlib interop ---\n");

	qd_context* ctx = qd_create_context(1024);

	qd_module* sensors = qd_get_module(ctx, "sens");
	qd_register_function(sensors, "temp", "( -- v:f64)", [](qd_context* c, void*) -> int {
		return qd_push_f(c, 21.75);
	}, NULL);
	qd_register_function(sensors, "label", "( -- s:str)", [](qd_context* c, void*) -> int {
		return qd_push_s(c, "TEMP");
	}, NULL);
	qd_build(sensors);

	qd_module* app = qd_get_module(ctx, "app");
	qd_add_script(app,
		"use sens\n"
		"use strconv\n"
		"fn report( -- ) {\n"
		"    sens::label print \"=\" print\n"
		"    sens::temp strconv::format_float print nl\n"
		"}\n"
	);
	qd_build(app);
	check("app compiled (stdlib interop)", qd_is_compiled(app));

	qd_execute(ctx, "app::report");

	qd_free_context(ctx);
}

void test_context_userdata() {
	printf("--- Context-level userdata ---\n");

	qd_context* ctx = qd_create_context(1024);

	int game_score = 999;
	qd_set_userdata(ctx, &game_score);

	qd_module* g = qd_get_module(ctx, "game");
	qd_register_function(g, "score", "( -- v:i64)", [](qd_context* c, void*) -> int {
		int* score = static_cast<int*>(qd_get_userdata(c));
		return qd_push_i(c, *score);
	}, NULL);
	qd_build(g);

	qd_module* t6 = qd_get_module(ctx, "t6");
	qd_add_script(t6,
		"use game\n"
		"fn show( -- ) { game::score print nl }\n"
	);
	qd_build(t6);
	check("t6 compiled", qd_is_compiled(t6));

	qd_execute(ctx, "t6::show");

	qd_free_context(ctx);
}

void test_many_functions() {
	printf("--- Module with many native functions ---\n");

	qd_context* ctx = qd_create_context(1024);

	qd_module* ops = qd_get_module(ctx, "ops");
	qd_register_function(ops, "one",   "( -- v:i64)", [](qd_context* c, void*) -> int { return qd_push_i(c, 1); }, NULL);
	qd_register_function(ops, "two",   "( -- v:i64)", [](qd_context* c, void*) -> int { return qd_push_i(c, 2); }, NULL);
	qd_register_function(ops, "three", "( -- v:i64)", [](qd_context* c, void*) -> int { return qd_push_i(c, 3); }, NULL);
	qd_register_function(ops, "four",  "( -- v:i64)", [](qd_context* c, void*) -> int { return qd_push_i(c, 4); }, NULL);
	qd_register_function(ops, "five",  "( -- v:i64)", [](qd_context* c, void*) -> int { return qd_push_i(c, 5); }, NULL);
	qd_register_function(ops, "sum2",  "(a:i64 b:i64 -- r:i64)", native_add, NULL);
	qd_build(ops);

	qd_module* t7 = qd_get_module(ctx, "t7");
	qd_add_script(t7,
		"use ops\n"
		"fn run( -- ) {\n"
		"    ops::one ops::two ops::sum2\n"
		"    ops::three ops::sum2\n"
		"    ops::four ops::sum2\n"
		"    ops::five ops::sum2\n"
		"    print nl\n"
		"}\n"
	);
	qd_build(t7);
	check("t7 compiled", qd_is_compiled(t7));

	qd_execute(ctx, "t7::run");

	qd_free_context(ctx);
}

void test_multi_file_stdlib_module() {
	printf("--- Script using a stdlib module of several files ---\n");

	// ct is one file per container, each brought in by ct.qd's `use pair.qd` and the like.
	// qd_build used to load whichever single file of a module came first, and look for the
	// `use`d siblings among the stdlib modules, so `ct::Pair` was never defined.
	qd_context* ctx = qd_create_context(1024);

	qd_module* t8 = qd_get_module(ctx, "t8");
	qd_add_script(t8,
		"use ct\n"
		"fn run( -- ) {\n"
		"    ct::Pair<i64, i64> { first = 7 second = 13 } -> p\n"
		"    p first p second + print nl\n"
		"}\n"
	);
	qd_build(t8);
	check("t8 compiled (multi-file stdlib module)", qd_is_compiled(t8));

	qd_execute(ctx, "t8::run");

	qd_free_context(ctx);
}

// A function of a used module can be run by its bare name through the module that uses it.
// The names come from nm, which on macOS prints every symbol with an underscore before it.
void test_used_module_function_by_name() {
	printf("--- A used module's function by its bare name ---\n");

	qd_context* ctx = qd_create_context(1024);

	qd_module* t9 = qd_get_module(ctx, "t9");
	qd_add_script(t9,
		"use path\n"
		"fn run( -- s:str) { \"dir/file.txt\" path::ext }\n"
	);
	qd_build(t9);
	check("t9 compiled", qd_is_compiled(t9));

	qd_push_s(ctx, "dir/file.txt");
	qd_execute(ctx, "t9::ext");
	qd_execute(ctx, "t9::run");
	qd_eq(ctx);
	qd_stack_element_t same;
	check("t9::ext found and run", qd_stack_pop(ctx->st, &same) == QD_STACK_OK && same.value.i == 1);

	qd_free_context(ctx);
}

// A script with a syntax error is not compiled. The parse errors went unchecked, so a
// broken function was dropped and the rest built as if nothing were wrong.
void test_syntax_error_fails_build() {
	printf("--- A syntax error fails the build ---\n");

	qd_context* ctx = qd_create_context(1024);
	qd_module* broken = qd_get_module(ctx, "broken");
	qd_add_script(broken, "fn fine( -- v:i64) { 1 }\nfn bad( { 2 }\n");
	qd_build(broken);
	check("module with a syntax error is not compiled", !qd_is_compiled(broken));
	qd_free_context(ctx);
}

// A script that uses a module there is none of is not compiled. The script is validated as
// a module, which leaves a missing `use` unreported, and the loader skipped what it could not
// find: the build went on and failed at load time, on an undefined symbol.
void test_missing_module_fails_build() {
	printf("--- A missing module fails the build ---\n");

	qd_context* ctx = qd_create_context(1024);
	qd_module* app = qd_get_module(ctx, "lost");
	qd_add_script(app, "use no_such_module\nfn go( -- v:i64) { 1 no_such_module::f }\n");
	qd_build(app);
	check("script using a missing module is not compiled", !qd_is_compiled(app));
	qd_free_context(ctx);
}

// A file a module loads by `use "file.qd"` may name what the file that uses it defines
void test_used_file_names_importer_struct() {
	printf("--- A used file names a struct of its importer ---\n");

	namespace fs = std::filesystem;
	const fs::path home = fs::temp_directory_path() / ("qd_embed_home_" + std::to_string(getpid()));
	const fs::path module = home / "quadrate" / "shapes";
	fs::create_directories(module / "more");
	std::ofstream(module / "api.qd") << "use \"more/deep.qd\"\n"
										"struct P { x:i64 }\n"
										"pub fn go( -- n:i64) { P { x = 4 } geta }\n";
	std::ofstream(module / "more" / "deep.qd") << "fn geta(p:P -- n:i64) { <<x }\n";
	const char* oldHome = getenv("HOME");
	const std::string savedHome = oldHome ? oldHome : "";
	setenv("HOME", home.c_str(), 1);

	qd_context* ctx = qd_create_context(1024);
	qd_module* app = qd_get_module(ctx, "drawer");
	qd_add_script(app, "use shapes\nfn go( -- n:i64) { shapes::go }\n");
	qd_build(app);
	check("module whose used file names its struct compiled", qd_is_compiled(app));
	if (qd_is_compiled(app)) {
		qd_execute(ctx, "drawer::go");
		int64_t n = 0;
		qd_pop_i(ctx, &n);
		check("used file reads its importer's struct", n == 4);
	}
	qd_free_context(ctx);

	if (oldHome) {
		setenv("HOME", savedHome.c_str(), 1);
	} else {
		unsetenv("HOME");
	}
	fs::remove_all(home);
}

// A .deps file may name a library by the path it had on another machine, and the library
// directory may have a space in its path
void test_library_deps() {
	printf("--- Library dependencies ---\n");

	namespace fs = std::filesystem;
	const std::string libDir = Qd::findLibraryDir();
	const std::string runtime = Qd::findStaticLib(libDir, "rt");
	const std::string strings = Qd::findStaticLib(libDir, "strings");
	check("runtime and strings libraries found", !runtime.empty() && !strings.empty());
	if (runtime.empty() || strings.empty()) {
		return;
	}

	const fs::path moved = fs::temp_directory_path() / ("qd embed libs " + std::to_string(getpid()));
	fs::create_directories(moved / "quadrate");
	fs::copy_file(runtime, moved / "quadrate" / "librt.a");
	fs::copy_file(strings, moved / "quadrate" / "libother.a");
	std::ofstream(moved / "quadrate" / "librt.deps") << "/nonexistent/build/libother.a\n-lother\n";
	const char* oldLibDir = getenv("QUADRATE_LIBDIR");
	const std::string savedLibDir = oldLibDir ? oldLibDir : "";
	setenv("QUADRATE_LIBDIR", moved.c_str(), 1);

	qd_context* ctx = qd_create_context(1024);
	qd_module* app = qd_get_module(ctx, "moved");
	qd_add_script(app, "fn go( -- n:i64) { 7 }");
	qd_build(app);
	check("module linked with a moved library compiled", qd_is_compiled(app));
	if (qd_is_compiled(app)) {
		qd_execute(ctx, "moved::go");
		int64_t n = 0;
		qd_pop_i(ctx, &n);
		check("module linked with a moved library runs", n == 7);
	}
	qd_free_context(ctx);

	if (oldLibDir) {
		setenv("QUADRATE_LIBDIR", savedLibDir.c_str(), 1);
	} else {
		unsetenv("QUADRATE_LIBDIR");
	}
	fs::remove_all(moved);
}

// Building a module again builds what it holds now
void test_rebuild() {
	printf("--- Rebuilding a module ---\n");

	qd_context* ctx = qd_create_context(1024);
	qd_module* app = qd_get_module(ctx, "again");
	qd_add_script(app, "fn one( -- v:i64) { 1 }");
	qd_build(app);
	check("first build compiled", qd_is_compiled(app));

	qd_add_script(app, "fn two( -- v:i64) { 2 }");
	qd_build(app);
	check("second build compiled", qd_is_compiled(app));

	qd_execute(ctx, "again::one again::two");
	int64_t two = 0;
	int64_t one = 0;
	qd_pop_i(ctx, &two);
	qd_pop_i(ctx, &one);
	check("both builds' functions run", one == 1 && two == 2);
	qd_free_context(ctx);
}

int main(void) {
	printf("=== Comprehensive Embedding API Test ===\n\n");

	qd_context* ctx = qd_create_context(1024);
	test_native_with_inputs(ctx);
	qd_free_context(ctx);

	test_userdata();
	test_multiple_returns();
	test_string_roundtrip();
	test_native_only_module();
	test_mixed_native_and_script();
	test_cross_module_typed_stdlib();
	test_context_userdata();
	test_many_functions();
	test_multi_file_stdlib_module();
	test_used_module_function_by_name();
	test_syntax_error_fails_build();
	test_missing_module_fails_build();
	test_used_file_names_importer_struct();
	test_library_deps();
	test_rebuild();

	printf("\n=== Results: %d passed, %d failed ===\n", g_tests_passed, g_tests_failed);
	if (g_tests_failed == 0) {
		printf("=== All comprehensive tests passed ===\n");
	}
	return g_tests_failed > 0 ? 1 : 0;
}
