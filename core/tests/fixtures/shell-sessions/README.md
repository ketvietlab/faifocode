# Recorded shell sessions

The output of real shells started with FaifoCode's shell integration, on an 80 by 24 terminal. Each
runs the commands of `steps` in `core/tests/ShellIntegrationTest.cpp`, which replays them.

To record them again, for example after changing a script:

```sh
FAIFOCODE_RECORD_SHELL_SESSIONS=/tmp/sessions \
FAIFOCODE_TEST_SHELLS=/path/to/bash-5/bash:/path/to/fish-3/fish:/path/to/fish-4/fish \
    build/lite-dev/faifocode_shell_integration_tests marksRealShells
```

Copy the files here under a name that ends in `.session`. The test runs in an empty home folder
and replaces its path and the host name; check that neither is left before committing.
