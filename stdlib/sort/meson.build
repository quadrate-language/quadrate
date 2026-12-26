# libsort - Quadrate Standard Library - Sort Module
# The natural-order words, over an array of any element type

qdsort_sources = files(
	'src/sort.c',
)

# Native registration table, generated from the .qd import block
sort_register_c = custom_target('sort-register',
	input: files('qd/sort/sort.qd'),
	output: 'sort_register.c',
	command: [gen_module_register, '--module', 'sort', '@INPUT@', '@OUTPUT@']
)

qdsort_inc = include_directories('include')

# Static library only. The sort module's own tests are tests/qd/stdlib/sort_test.qd.
qdsort_static = static_library('sort',
	qdsort_sources,
	sort_register_c,
	include_directories: qdsort_inc,
	dependencies: qdrt_static_dep,
	c_args: ['-ffunction-sections', '-fdata-sections'],
	install: false
)

# Dependency declaration for other parts of the build
qdsort_dep = declare_dependency(
	link_with: qdsort_static,
	include_directories: qdsort_inc
)
