quadlsp_sources = files(
	'src/main.cc',
	'src/lsp_completion.cc',
	'src/lsp_input.cc',
	'src/lsp_navigation.cc',
	'src/lsp_text.cc',
)

# jansson_dep is declared in root meson.build
# Include qdrt source directory for platform headers
qdrt_src_inc = include_directories('../../lib/rt')

quadlsp_exe = executable('quadlsp',
	quadlsp_sources,
	include_directories: [version_inc, qdrt_src_inc],
	dependencies: [qc_dep, qdcli_dep, jansson_dep, qdrt_dep, qdplatform_dep],
	install: true
)

# LSP tests
if get_option('build_tests')
	# Basic LSP tests
	test_lsp_script = find_program('tests/test_lsp.py', required: false)
	if test_lsp_script.found()
		test('test_lsp',
			test_lsp_script,
			depends: [quadlsp_exe],
			timeout: 120
		)
	endif

	# Extended LSP tests (edge cases, error handling)
	test_lsp_extended_script = find_program('tests/test_lsp_extended.py', required: false)
	if test_lsp_extended_script.found()
		test('test_lsp_extended',
			test_lsp_extended_script,
			depends: [quadlsp_exe],
			timeout: 60
		)
	endif

	# Stress tests (performance, load testing)
	test_lsp_stress_script = find_program('tests/test_lsp_stress.py', required: false)
	if test_lsp_stress_script.found()
		test('test_lsp_stress',
			test_lsp_stress_script,
			depends: [quadlsp_exe],
			timeout: 120
		)
	endif

	# Feature tests (hover, go-to-definition, find references, etc.)
	test_lsp_features_script = find_program('tests/test_lsp_features.py', required: false)
	if test_lsp_features_script.found()
		test('test_lsp_features',
			test_lsp_features_script,
			depends: [quadlsp_exe, quadlint],
			timeout: 60
		)
	endif

	# Comprehensive tests (all LSP features)
	test_lsp_comprehensive_script = find_program('tests/test_lsp_comprehensive.py', required: false)
	if test_lsp_comprehensive_script.found()
		test('test_lsp_comprehensive',
			test_lsp_comprehensive_script,
			depends: [quadlsp_exe],
			timeout: 180
		)
	endif

	# Completion tests (context-aware, type, module completions)
	test_lsp_completion_script = find_program('tests/test_lsp_completion.py', required: false)
	if test_lsp_completion_script.found()
		test('test_lsp_completion',
			test_lsp_completion_script,
			depends: [quadlsp_exe],
			timeout: 60
		)
	endif

	# Robustness tests (hostile clients: bad framing, bad ids, huge documents).
	# Longer timeout than the others: several cases feed the server megabytes on
	# purpose to check the reply comes back rather than the process dying.
	test_lsp_robustness_script = find_program('tests/test_lsp_robustness.py', required: false)
	if test_lsp_robustness_script.found()
		test('test_lsp_robustness',
			test_lsp_robustness_script,
			depends: [quadlsp_exe],
			timeout: 300
		)
	endif
endif
