unit_check_dep = subproject('unit-check').get_variable('unit_check_dep')

test_http = executable('test_http',
	'test_http.c',
	dependencies: [qdhttp_dep, qdtls_dep, qdrt_static_dep, unit_check_dep, openssl_dep, crypto_dep, dependency('threads')],
	c_args: ['-Wno-sign-conversion'] + openssl_args,
	build_by_default: true
)

test('test_http', test_http, timeout: 30)
