package main

import (
	"bytes"
	"context"
	"crypto/rand"
	"embed"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"html/template"
	"io"
	"log"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
)

//go:embed templates/*
var templates embed.FS

var (
	addr         string
	sandboxImage string
	timeout      time.Duration
)

type RunRequest struct {
	Code string `json:"code"`
}

type RunResponse struct {
	Output string `json:"output,omitempty"`
	Error  string `json:"error,omitempty"`
}

const (
	// Largest request body accepted, before decoding. Generous next to the 64KB
	// code cap so a slightly-over payload gets a clear error rather than a
	// connection reset.
	maxRequestBytes = 256 * 1024
	maxCodeBytes    = 64 * 1024
	// Concurrent sandbox containers. Each is capped at 64MB / 0.5 CPU.
	maxConcurrentRuns = 8
	fmtTimeout        = 5 * time.Second
	// How long to wait for the daemon to remove a timed-out container.
	cleanupTimeout = 10 * time.Second
	// Most output kept from one sandbox, stdout and stderr combined. It is held in
	// this process, where the container's memory limit does not apply.
	maxOutputBytes = 256 * 1024
)

// errOutputLimit reports that a sandbox was stopped for exceeding maxOutputBytes.
var errOutputLimit = errors.New("output exceeded limit")

// runSlots bounds how many sandboxes run at once; a full channel sheds load.
var runSlots = make(chan struct{}, maxConcurrentRuns)

func main() {
	flag.StringVar(&addr, "addr", ":8080", "listen address")
	flag.StringVar(&sandboxImage, "image", "quadrate-sandbox", "Docker sandbox image")
	flag.DurationVar(&timeout, "timeout", 5*time.Second, "execution timeout")
	flag.Parse()

	// Verify Docker is available
	if err := exec.Command("docker", "version").Run(); err != nil {
		log.Fatalf("Docker not available: %v", err)
	}

	// Verify sandbox image exists
	if err := exec.Command("docker", "image", "inspect", sandboxImage).Run(); err != nil {
		log.Fatalf("Sandbox image '%s' not found. Build it with: tools/playground/build-sandbox.sh", sandboxImage)
	}

	tmpl, err := template.ParseFS(templates, "templates/*.html")
	if err != nil {
		log.Fatalf("failed to parse templates: %v", err)
	}

	http.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/" {
			http.NotFound(w, r)
			return
		}
		if err := tmpl.ExecuteTemplate(w, "index.html", nil); err != nil {
			log.Printf("failed to render index template: %v", err)
		}
	})

	http.HandleFunc("/favicon.ico", func(w http.ResponseWriter, r *http.Request) {
		data, _ := templates.ReadFile("templates/favicon.ico")
		w.Header().Set("Content-Type", "image/x-icon")
		w.Write(data)
	})

	http.HandleFunc("/run", handleRun)
	http.HandleFunc("/fmt", handleFmt)

	log.Printf("Quadrate Playground listening on %s (image: %s)", addr, sandboxImage)

	// Explicit timeouts: the zero-value Server has none, so a client that opens a
	// connection and dribbles bytes holds a goroutine indefinitely.
	srv := &http.Server{
		Addr:              addr,
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       30 * time.Second,
		WriteTimeout:      2 * time.Minute,
		IdleTimeout:       2 * time.Minute,
	}
	log.Fatal(srv.ListenAndServe())
}

func handleRun(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}

	// Cap the body before decoding, not after: the 64KB check below only sees
	// req.Code, by which point an arbitrarily large body has already been read
	// into memory.
	r.Body = http.MaxBytesReader(w, r.Body, maxRequestBytes)

	var req RunRequest
	if err := json.NewDecoder(r.Body).Decode(&req); err != nil {
		writeJSON(w, http.StatusBadRequest, RunResponse{Error: "invalid request"})
		return
	}

	if len(req.Code) > maxCodeBytes {
		writeJSON(w, http.StatusBadRequest, RunResponse{Error: "code exceeds 64KB limit"})
		return
	}

	// One container per request at 64MB and 0.5 CPU, so unbounded concurrency is
	// an easy way to exhaust the host. Shed load rather than queueing behind the
	// execution timeout.
	select {
	case runSlots <- struct{}{}:
		defer func() { <-runSlots }()
	default:
		writeJSON(w, http.StatusServiceUnavailable, RunResponse{Error: "server busy, try again"})
		return
	}

	if req.Code == "" {
		writeJSON(w, http.StatusBadRequest, RunResponse{Error: "no code provided"})
		return
	}

	output, err := runCode(req.Code)
	if err != nil {
		writeJSON(w, http.StatusOK, RunResponse{Error: err.Error(), Output: output})
		return
	}

	writeJSON(w, http.StatusOK, RunResponse{Output: output})
}

// outputLimit is a byte budget shared by a sandbox's stdout and stderr.
type outputLimit struct {
	mu        sync.Mutex
	remaining int
	exceeded  func() // called when output is dropped; must be safe to call repeatedly
}

// limitedWriter passes writes to w until the shared budget is spent, then
// discards the rest.
type limitedWriter struct {
	w     io.Writer
	limit *outputLimit
}

func (lw limitedWriter) Write(p []byte) (int, error) {
	l := lw.limit
	l.mu.Lock()
	defer l.mu.Unlock()
	keep := p
	if len(p) > l.remaining {
		keep = p[:l.remaining]
		l.exceeded()
	}
	l.remaining -= len(keep)
	if n, err := lw.w.Write(keep); err != nil {
		return n, err
	}
	return len(p), nil
}

// runSandbox runs command (a program in the sandbox image and its arguments) in a
// fresh container, and returns only once the container is gone (or removing it
// failed), so callers can hold a run slot for the container's whole life. It
// returns context.DeadlineExceeded on timeout, and errOutputLimit if the run was
// stopped for writing more than maxOutputBytes, in which case stdout and stderr
// hold the output up to that point.
func runSandbox(limit time.Duration, stdin io.Reader, stdout, stderr io.Writer, dockerFlags, command []string) error {
	name := "quadrate-playground-" + rand.Text()

	cmdArgs := []string{"run",
		"--rm",
		"--name", name,
		"--network", "none",
		// Output is read from the attached CLI; don't let the daemon also write
		// it to disk.
		"--log-driver", "none",
		"--read-only",
		"--security-opt", "no-new-privileges",
		"--cap-drop", "ALL",
		"-e", "NO_COLOR=1",
		// Backstop for when the removal below cannot happen, such as the server
		// dying mid-run. As PID 1, timeout takes every other process in the
		// container with it when it exits. It starts after our own clock does,
		// so it never cuts a run short.
		"--entrypoint", "timeout",
	}
	cmdArgs = append(cmdArgs, dockerFlags...)
	cmdArgs = append(cmdArgs, sandboxImage,
		"-s", "KILL", strconv.FormatFloat(limit.Seconds(), 'f', -1, 64))
	cmdArgs = append(cmdArgs, command...)

	parent, stop := context.WithCancelCause(context.Background())
	defer stop(nil)
	ctx, cancel := context.WithTimeout(parent, limit)
	defer cancel()

	budget := &outputLimit{remaining: maxOutputBytes, exceeded: func() { stop(errOutputLimit) }}

	cmd := exec.CommandContext(ctx, "docker", cmdArgs...)
	cmd.Stdin = stdin
	cmd.Stdout = limitedWriter{stdout, budget}
	cmd.Stderr = limitedWriter{stderr, budget}
	// Don't wait forever on output pipes held open by a child of the killed CLI.
	cmd.WaitDelay = time.Second

	err := cmd.Run()
	if ctx.Err() != nil {
		// Only the docker CLI was killed; the container belongs to the daemon.
		removeContainer(name)
		return context.Cause(ctx)
	}
	return err
}

// removeContainer force-removes a container, killing it if it is running.
func removeContainer(name string) {
	ctx, cancel := context.WithTimeout(context.Background(), cleanupTimeout)
	defer cancel()
	// This may lose a race with --rm, in which case the error is harmless.
	if out, err := exec.CommandContext(ctx, "docker", "rm", "-f", name).CombinedOutput(); err != nil {
		log.Printf("failed to remove container %s: %v: %s", name, err, bytes.TrimSpace(out))
	}
}

func runCode(code string) (string, error) {
	tmpDir, err := os.MkdirTemp("/var/lib/playground", "run-*")
	if err != nil {
		return "", fmt.Errorf("failed to create temp directory: %v", err)
	}
	defer os.RemoveAll(tmpDir)

	srcFile := filepath.Join(tmpDir, "main.qd")
	if err := os.WriteFile(srcFile, []byte(code), 0644); err != nil {
		return "", fmt.Errorf("failed to write source: %v", err)
	}

	// Make the dir and source readable by the (possibly different) uid the
	// sandbox container runs as.
	if err := os.Chmod(srcFile, 0644); err != nil {
		return "", fmt.Errorf("failed to set source permissions: %v", err)
	}
	if err := os.Chmod(tmpDir, 0755); err != nil {
		return "", fmt.Errorf("failed to set temp dir permissions: %v", err)
	}

	var stdout, stderr bytes.Buffer
	err = runSandbox(timeout, nil, &stdout, &stderr,
		[]string{
			"--tmpfs", "/tmp:rw,exec,nosuid,size=16m",
			"--memory", "64m",
			"--cpus", "0.5",
			"--pids-limit", "32",
			"-v", tmpDir + ":/sandbox:ro",
		},
		[]string{"quadc", "-r", "/sandbox/main.qd"},
	)

	output := stdout.String()
	if stderr.Len() > 0 {
		if output != "" {
			output += "\n"
		}
		output += stderr.String()
	}

	if errors.Is(err, context.DeadlineExceeded) {
		return output, fmt.Errorf("execution timed out after %v", timeout)
	}
	if errors.Is(err, errOutputLimit) {
		return output, fmt.Errorf("execution stopped: output truncated at %dKB", maxOutputBytes/1024)
	}

	if err != nil {
		if output == "" {
			return "", fmt.Errorf("execution failed: %v", err)
		}
		return output, fmt.Errorf("execution failed")
	}

	return output, nil
}

type FmtResponse struct {
	Code  string `json:"code,omitempty"`
	Error string `json:"error,omitempty"`
}

func handleFmt(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}

	r.Body = http.MaxBytesReader(w, r.Body, maxRequestBytes)

	var req RunRequest
	if err := json.NewDecoder(r.Body).Decode(&req); err != nil {
		writeJSON(w, http.StatusBadRequest, FmtResponse{Error: "invalid request"})
		return
	}

	if req.Code == "" {
		writeJSON(w, http.StatusBadRequest, FmtResponse{Error: "no code provided"})
		return
	}

	if len(req.Code) > maxCodeBytes {
		writeJSON(w, http.StatusBadRequest, FmtResponse{Error: "code exceeds 64KB limit"})
		return
	}

	// Formatting spawns a container too, so it shares the concurrency budget.
	select {
	case runSlots <- struct{}{}:
		defer func() { <-runSlots }()
	default:
		writeJSON(w, http.StatusServiceUnavailable, FmtResponse{Error: "server busy, try again"})
		return
	}

	var stdout, stderr bytes.Buffer
	err := runSandbox(fmtTimeout, strings.NewReader(req.Code), &stdout, &stderr,
		[]string{
			"--memory", "32m",
			"--cpus", "0.25",
			"--pids-limit", "8",
			"-i",
		},
		[]string{"quadfmt", "-"},
	)
	if errors.Is(err, context.DeadlineExceeded) {
		writeJSON(w, http.StatusOK, FmtResponse{Error: fmt.Sprintf("formatting timed out after %v", fmtTimeout)})
		return
	}
	if errors.Is(err, errOutputLimit) {
		// Never return partial code: the editor would replace the user's source.
		writeJSON(w, http.StatusOK, FmtResponse{Error: fmt.Sprintf("formatted output exceeds %dKB limit", maxOutputBytes/1024)})
		return
	}
	if err != nil {
		errMsg := stderr.String()
		if errMsg == "" {
			errMsg = "formatting failed"
		}
		writeJSON(w, http.StatusOK, FmtResponse{Error: errMsg})
		return
	}

	writeJSON(w, http.StatusOK, FmtResponse{Code: stdout.String()})
}

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	if err := json.NewEncoder(w).Encode(v); err != nil {
		log.Printf("writeJSON: failed to encode response: %v", err)
	}
}
