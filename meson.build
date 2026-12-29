project('quadrate', ['c', 'cpp'],
		version: run_command('sh', '-c',
				'cd "$MESON_SOURCE_ROOT" && (git describe --tags --abbrev=0 2>/dev/null || echo 0.0.0-unknown)',
				check: true).stdout().strip(),
		default_options: [
				'c_std=c11',
				'cpp_std=c++20',
				'warning_level=3',
				'werror=true',
				'b_pie=true',
				'wrap_mode=default',
		])

# Common compiler arguments (warning_level=3 already adds -Wall -Wextra -Wpedantic)
common_args = [
		'-Wconversion',
		'-Wsign-conversion',
		'-Wshadow',
		'-Wcast-align',
		'-Wunused',
		'-Wnull-dereference',
		'-Wdouble-promotion',
		'-Wformat=2',
]

# C++ specific warnings
cpp_args = [
		'-Wnon-virtual-dtor',
		'-Wold-style-cast',
		'-Woverloaded-virtual',
]

# Add compiler arguments
add_project_arguments(common_args, language: ['c', 'cpp'])
add_project_arguments(cpp_args, language: 'cpp')

# Haiku: meson's b_pie is disabled (see Makefile) because clang's -fPIE
# emits R_X86_64_PC32 relocations against preemptible symbols that ld.lld
# rejects in a PIE link. Supply -fPIC for compilation (GOT-indirect refs)
# and -pie for linking, preserving PIE executables without the bad relocs.
if host_machine.system() == 'haiku'
	add_project_arguments('-fPIC', language: ['c', 'cpp'])
	add_project_link_arguments('-pie', language: ['c', 'cpp'])
endif

# Where a binary's own directory is in a runpath, and what the shared libraries are called.
# They are libqdrt.so and libqd.so on macOS too: the Makefile, the JIT and lib/qd look for
# those names.
if host_machine.system() == 'darwin'
	rpath_origin = '@loader_path'
	shared_suffix = 'so'
else
	rpath_origin = '$ORIGIN'
	shared_suffix = []
endif

fs_root = import('fs')

# The command-line tools embed the compiler, so asking for them implies it.
# lib/meson.build reads this; nothing else should call get_option('build_compiler').
build_compiler = get_option('build_compiler') or get_option('build_tools')

# Platform-aware data directory (Haiku uses 'data' instead of 'share')
if host_machine.system() == 'haiku'
    dist_datadir = 'dist/data'
else
    dist_datadir = 'dist/share'
endif

# Subdirectories
subdir('lib')

# Must come after lib/, which defines the deps the modules build against.
# Skipping them leaves the core libraries, which is what an embedder linking
# lib/interp wants: tls needs OpenSSL, os needs stdc++fs, io and thread need
# pthreads, and nothing in lib/ depends on any of them.
if get_option('build_stdlib')
	subdir('stdlib')
endif

# The command-line tools need LLVM. Disabling them leaves the libraries, which
# is what an embedded target wants: lib/rt and lib/interp run Quadrate without
# a compiler, and nothing there depends on LLVM.
if get_option('build_tools')
	# Only the cmd/ tools use it, so it is resolved only when they are built.
	jansson_dep = dependency('jansson', version: '>=2.14', required: true, fallback: ['jansson', 'jansson_dep'],
		include_type: 'system')

	# The tools' shared code: it reads qd.json, so it needs jansson, and resolves modules through lib/qc
	subdir('lib/cli')
	subdir('cmd')
endif

# Absent in the floppy distribution's source subset. The language tests drive
# the compiler, so they go with the tools.
if fs_root.is_dir('tests') and get_option('build_tools')
	subdir('tests')
endif

# Examples (optional). They are compiled with quadc, so they go with the tools.
if get_option('build_examples') and get_option('build_tools')
		subdir('examples')
endif

# Fuzzing targets (optional, requires clang)
if get_option('build_fuzz')
		subdir('tests/fuzz')
endif

# Test setup for valgrind
if get_option('build_tests')
		valgrind = find_program('valgrind', required: false)
		if valgrind.found()
				# Valgrind runs one thread at a time. Without fair-sched a busy thread can keep
				# the others from running for seconds, and tests of timeouts then fail. 'try'
				# does without where the platform has no support for it.
				add_test_setup('valgrind',
						exe_wrapper: [valgrind,
								'--fair-sched=try',
								'--leak-check=full',
								'--show-leak-kinds=definite,indirect,possible',
								'--track-fds=yes',
								'--track-origins=yes',
								'--error-exitcode=1'],
						timeout_multiplier: 10)
		endif
endif
