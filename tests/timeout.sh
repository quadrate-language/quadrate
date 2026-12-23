# Sourced by the test scripts: makes `timeout SECONDS COMMAND...` available where
# GNU coreutils is not installed, as on a stock macOS.
#
# Prefers the real thing, then Homebrew's gtimeout, then a perl version with the
# same exit codes: 124 on a timeout, 128+N when signal N killed the command, 127
# when it does not exist. Only the plain form is supported, not GNU's options.

if ! command -v timeout > /dev/null 2>&1; then
    if command -v gtimeout > /dev/null 2>&1; then
        timeout() { gtimeout "$@"; }
    else
        # The command gets its own process group, so that a timeout also kills what
        # it started: a surviving grandchild would hold a $(...) pipe open.
        timeout() {
            perl -e '
                use strict;
                use POSIX ();
                my $secs = shift @ARGV;
                my $pid = fork();
                defined $pid or die "timeout: fork: $!\n";
                if (!$pid) {
                    setpgrp(0, 0);
                    no warnings "exec";
                    exec { $ARGV[0] } @ARGV;
                    my $missing = $!{ENOENT};
                    print STDERR "timeout: $ARGV[0]: $!\n";
                    POSIX::_exit($missing ? 127 : 126);
                }
                setpgrp($pid, 0);
                my $stop = sub { kill $_[0], -$pid; waitpid($pid, 0); exit $_[1] };
                $SIG{ALRM} = sub { $stop->("KILL", 124) };
                $SIG{HUP} = sub { $stop->("HUP", 129) };
                $SIG{INT} = sub { $stop->("INT", 130) };
                $SIG{TERM} = sub { $stop->("TERM", 143) };
                alarm $secs;
                waitpid($pid, 0);
                exit(($? & 127) ? 128 + ($? & 127) : $? >> 8);
            ' "$@"
        }
    fi
fi
