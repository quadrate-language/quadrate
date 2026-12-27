# unit-check library (subproject only)
unit_check_dep = subproject('unit-check').get_variable('unit_check_dep')

test_runtime = executable('test_runtime',
	'test_runtime.c',
	include_directories: include_directories('..'), # src/platform/exe_path_platform.h
	dependencies: [qdrt_static_dep, unit_check_dep],
	c_args: ['-Wno-sign-conversion'],
	build_by_default: true
)

test('test_runtime', test_runtime)

# The freestanding runtime, run on the host. It is built hosted so that qd_context is laid out
# as the test sees it, and its stand-ins for libc are renamed so that they do not replace the
# real write and free in the test binary.
freestanding_hosted = static_library('freestanding_hosted',
	'../src/freestanding.c',
	include_directories: qdrt_inc,
	c_args: ['-fno-builtin', '-Wno-unused-parameter',
		'-Dwrite=freestanding_write', '-Dfree=freestanding_free',
		'-Dmemcpy=freestanding_memcpy', '-Dmemset=freestanding_memset'],
	install: false
)

test_freestanding = executable('test_freestanding',
	'test_freestanding.c',
	include_directories: qdrt_inc,
	link_with: freestanding_hosted,
	dependencies: [unit_check_dep],
	build_by_default: true
)

test('test_freestanding', test_freestanding)
