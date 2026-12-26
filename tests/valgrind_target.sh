# Sourced by the test runners: the quadc flags for a program that runs under valgrind.
#
# quadc compiles for the CPU it runs on, and valgrind does not emulate AVX-512: on a machine
# that has it, a program with a select between two floats dies of an illegal instruction there.
# Naming the host as the target compiles for its architecture's generic CPU instead.
# Usage: valgrind_quadc_flags
valgrind_quadc_flags() {
    local triple
    triple=$(clang -dumpmachine) || return 1
    echo "--target $triple"
}
