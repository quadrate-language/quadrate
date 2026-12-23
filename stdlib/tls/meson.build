# libtls - Quadrate Standard Library - TLS Module
# Provides TLS/SSL encryption on top of TCP sockets

cc = meson.get_compiler('c')

# Homebrew's OpenSSL is keg-only, and its clang does not search Homebrew's own lib directory, so on
# macOS neither the headers nor the libraries need be on a default path. The versioned directories
# come first: `openssl` moves to the next major version on an upgrade, away from the headers used here.
openssl_prefix = ''
if host_machine.system() == 'darwin'
	brew_opt = host_machine.cpu_family() == 'aarch64' ? '/opt/homebrew/opt' : '/usr/local/opt'
	foreach keg : ['openssl@4', 'openssl@3', 'openssl']
		if openssl_prefix == '' and fs_root.is_file(brew_opt / keg / 'lib/libssl.dylib')
			openssl_prefix = brew_opt / keg
		endif
	endforeach
endif

if openssl_prefix != ''
	openssl_libdir = openssl_prefix / 'lib'
	openssl_dep = cc.find_library('ssl', dirs: openssl_libdir)
	crypto_dep = cc.find_library('crypto', dirs: openssl_libdir)
	openssl_args = ['-isystem', openssl_prefix / 'include']
	openssl_link_flag = '-L' + openssl_libdir
else
	openssl_dep = cc.find_library('ssl')
	crypto_dep = cc.find_library('crypto')
	openssl_args = []
	openssl_link_flag = ''
endif

# What a program linking libtls.a needs, with the directory OpenSSL was found in: quadc and libqd read
# it beside the library
configure_file(
	input: 'libtls.deps.in',
	output: 'libtls.deps',
	configuration: {'OPENSSL_LIBDIR': openssl_link_flag}
)

qdtls_sources = files(
	'src/tls.c',
	'src/platform/openssl/tls_openssl.c',
)

# Native registration table, generated from the .qd import block
tls_register_c = custom_target('tls-register',
	input: files('qd/tls/tls.qd'),
	output: 'tls_register.c',
	command: [gen_module_register, '--module', 'tls', '@INPUT@', '@OUTPUT@']
)


qdtls_inc = include_directories('include', 'src')

# Static library only
qdtls_static = static_library('tls',
	qdtls_sources,
	tls_register_c,
	include_directories: qdtls_inc,
	dependencies: [qdrt_static_dep, openssl_dep, crypto_dep],
	c_args: ['-ffunction-sections', '-fdata-sections'] + openssl_args,
	install: false
)

# Dependency declaration for other parts of the build
qdtls_dep = declare_dependency(
	link_with: qdtls_static,
	include_directories: qdtls_inc
)
