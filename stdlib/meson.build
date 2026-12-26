# Standard library modules with a C backend. The pure-Quadrate ones carry no
# meson.build and are installed from their qd/ directory by the Makefile.
#
# Every module here builds a static library against qdrt_static_dep and adds
# only what it needs on top (threads, OpenSSL, stdc++fs). None of them needs the
# compiler, so none depends on qd_static_dep; keep it that way.
#
# Each module also compiles in a generated registration table so an embedder
# running the interpreter can make its words resolvable; see
# tools/gen_module_register.py.
gen_module_register = find_program(meson.project_source_root() / 'tools' / 'gen_module_register.py')

# Only the modules asked for, in this order. Only http depends on others: it
# speaks TLS through tls's platform layer and plain TCP through net's.
stdlib_modules = get_option('stdlib_modules')
if 'http' in stdlib_modules and 'tls' not in stdlib_modules
	error('stdlib_modules: http needs tls; add it')
endif
if 'http' in stdlib_modules and 'net' not in stdlib_modules
	error('stdlib_modules: http needs net; add it')
endif

foreach module : ['decimal', 'fmt', 'io', 'math', 'mem', 'net', 'os', 'signal', 'unicode', 'strings', 'strconv', 'testing', 'time', 'thread', 'tty', 'tls', 'http', 'log']
	if module in stdlib_modules
		subdir(module)
	endif
endforeach

# Not in the option: it depends on nothing but the runtime, and a build directory keeps the option's
# value from when it was set up, so one from before sort had a library would go on without it.
subdir('sort')
