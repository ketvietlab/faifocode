// Import this from every test that starts the sidecar with a fake SDK.
// FaifoEngine names the user's installed pair in these variables, so a test run from an agent's
// shell inherits them and the sidecar would load the real Claude instead of the fake one.
delete process.env.FAIFOCODE_CLAUDE_PAIR;
delete process.env.FAIFOCODE_CLAUDE_EXECUTABLE;
