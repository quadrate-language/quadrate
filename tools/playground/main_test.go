package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// fakeDocker puts a docker stand-in on PATH that logs its arguments and runs
// runBody for "docker run". It returns a function reading the logged calls.
func fakeDocker(t *testing.T, runBody string) func() []string {
	t.Helper()
	dir := t.TempDir()
	logFile := filepath.Join(dir, "calls")
	script := "#!/bin/sh\necho \"$*\" >> '" + logFile + "'\nif [ \"$1\" = run ]; then\n" + runBody + "\nfi\n"
	if err := os.WriteFile(filepath.Join(dir, "docker"), []byte(script), 0755); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", dir+string(os.PathListSeparator)+os.Getenv("PATH"))
	// The first run of a new executable can be slow (macOS scans it), which would
	// eat into the short limits the tests use.
	if err := exec.Command("docker", "version").Run(); err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(logFile); err != nil {
		t.Fatal(err)
	}
	return func() []string {
		data, err := os.ReadFile(logFile)
		if err != nil {
			t.Fatal(err)
		}
		return strings.Split(strings.TrimSpace(string(data)), "\n")
	}
}

func containerName(t *testing.T, runCall string) string {
	t.Helper()
	fields := strings.Fields(runCall)
	for i, f := range fields[:len(fields)-1] {
		if f == "--name" {
			return fields[i+1]
		}
	}
	t.Fatalf("no --name in %q", runCall)
	return ""
}

func TestRunSandboxRemovesContainerOnTimeout(t *testing.T) {
	calls := fakeDocker(t, "exec sleep 30")
	var out bytes.Buffer
	err := runSandbox(time.Second, nil, &out, &out, nil, []string{"quadc", "-r", "x.qd"})
	if !errors.Is(err, context.DeadlineExceeded) {
		t.Fatalf("err = %v, want DeadlineExceeded", err)
	}
	got := calls()
	if len(got) != 2 {
		t.Fatalf("docker calls = %q, want run then rm", got)
	}
	if want := "rm -f " + containerName(t, got[0]); got[1] != want {
		t.Errorf("cleanup call = %q, want %q", got[1], want)
	}
}

func TestRunSandboxNormalExit(t *testing.T) {
	calls := fakeDocker(t, "cat; exit 3")
	sandboxImage = "img"
	names := map[string]bool{}
	for range 2 {
		var out bytes.Buffer
		err := runSandbox(10*time.Second, strings.NewReader("hello"), &out, &out, []string{"-i"}, []string{"quadc", "-r", "x.qd"})
		if err == nil || errors.Is(err, context.DeadlineExceeded) {
			t.Fatalf("err = %v, want exit status", err)
		}
		if out.String() != "hello" {
			t.Errorf("output = %q", out.String())
		}
	}
	got := calls()
	if len(got) != 2 {
		t.Fatalf("docker calls = %q, want two runs and no rm", got)
	}
	for _, c := range got {
		names[containerName(t, c)] = true
		if !strings.Contains(c, "--entrypoint timeout ") || !strings.HasSuffix(c, " -i img -s KILL 10 quadc -r x.qd") {
			t.Errorf("no in-container time limit in %q", c)
		}
	}
	if len(names) != 2 {
		t.Errorf("container names not unique: %v", names)
	}
}

func TestRunSandboxStopsOnOutputLimit(t *testing.T) {
	// Both streams share one budget, so write to each.
	calls := fakeDocker(t, "yes err >&2 &\nexec yes out")
	var stdout, stderr bytes.Buffer
	start := time.Now()
	err := runSandbox(20*time.Second, nil, &stdout, &stderr, nil, []string{"quadc", "-r", "x.qd"})
	if !errors.Is(err, errOutputLimit) {
		t.Fatalf("err = %v, want errOutputLimit", err)
	}
	if d := time.Since(start); d > 10*time.Second {
		t.Errorf("run took %v, want it stopped early", d)
	}
	if n := stdout.Len() + stderr.Len(); n != maxOutputBytes {
		t.Errorf("kept %d bytes, want %d", n, maxOutputBytes)
	}
	got := calls()
	if len(got) != 2 {
		t.Fatalf("docker calls = %q, want run then rm", got)
	}
	if want := "rm -f " + containerName(t, got[0]); got[1] != want {
		t.Errorf("cleanup call = %q, want %q", got[1], want)
	}
	if !strings.Contains(got[0], " --log-driver none ") {
		t.Errorf("daemon logging not disabled in %q", got[0])
	}
}

func TestRunSandboxAllowsOutputAtLimit(t *testing.T) {
	fakeDocker(t, "cat")
	var stdout, stderr bytes.Buffer
	in := strings.Repeat("x", maxOutputBytes)
	if err := runSandbox(10*time.Second, strings.NewReader(in), &stdout, &stderr, nil, []string{"quadc"}); err != nil {
		t.Fatal(err)
	}
	if stdout.String() != in {
		t.Errorf("kept %d bytes, want %d", stdout.Len(), len(in))
	}
}

func TestHandleFmtRejectsTruncatedCode(t *testing.T) {
	fakeDocker(t, "exec yes")
	w := httptest.NewRecorder()
	handleFmt(w, httptest.NewRequest("POST", "/fmt", strings.NewReader(`{"code":"x"}`)))
	var resp FmtResponse
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
		t.Fatal(err)
	}
	if resp.Code != "" || !strings.Contains(resp.Error, "exceeds 256KB") {
		t.Errorf("got %d bytes of code, error %q", len(resp.Code), resp.Error)
	}
}

func TestHandleFmtRunsQuadfmt(t *testing.T) {
	calls := fakeDocker(t, "cat")
	sandboxImage = "img"
	w := httptest.NewRecorder()
	handleFmt(w, httptest.NewRequest("POST", "/fmt", strings.NewReader(`{"code":"fn main() {}"}`)))
	var resp FmtResponse
	if err := json.Unmarshal(w.Body.Bytes(), &resp); err != nil {
		t.Fatal(err)
	}
	if resp.Code != "fn main() {}" || resp.Error != "" {
		t.Errorf("response = %+v", resp)
	}
	if got := calls(); len(got) != 1 || !strings.HasSuffix(got[0], " -i img -s KILL 5 quadfmt -") {
		t.Errorf("docker calls = %q, want one running quadfmt on stdin", got)
	}
}
