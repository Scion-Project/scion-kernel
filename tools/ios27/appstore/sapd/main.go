// sapd serves the on-device AMS client using ipatool's SAP engine.
package main

/*
#include <dlfcn.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

// launchd gives a daemon that Apple's jetsam table does not list a 24 MB limit (6 MB x sweetmemscale 4) and
// ignores JetsamProperties in the job (tools/ios27/gpu/sbgl-test.c). The SAP engine (Unicorn plus the four
// asset images) needs far more, so sapd raises its own limit: MEMORYSTATUS_CMD_SET_JETSAM_TASK_LIMIT (6, MB,
// as root), else MEMORYSTATUS_CMD_INCREASE_JETSAM_TASK_LIMIT (22, own pid). The symbol is looked up at run
// time so the host build, where it is absent or refused, is unaffected. Returns 0 when either call worked.
// Where a silent sapd stops (20 Dec, phone 1: three builds exec'd, idle, and not one line): a mark from the
// loader's constructors, before Go's runtime starts; one from Go's package initialisation; one at main.
static void sapd_mark(const char *text) {
	int fd = open("/dev/console", O_WRONLY | O_NONBLOCK);
	if (fd >= 0) {
		(void)write(fd, text, strlen(text));
		close(fd);
	}
}
__attribute__((constructor)) static void sapd_loaded(void) {
	sapd_mark("sapd: stage 1: loaded (constructors run; Go's runtime not yet)\n");
}

static int sapd_raise_memory_limit(uint32_t mb, int *set_errno, int *inc_errno) {
	int (*control)(uint32_t, int32_t, uint32_t, void *, size_t) =
	    (int (*)(uint32_t, int32_t, uint32_t, void *, size_t))dlsym(RTLD_DEFAULT, "memorystatus_control");
	*set_errno = 0;
	*inc_errno = 0;
	if (control == NULL) {
		*set_errno = ENOSYS;
		return -1;
	}
	if (control(6, getpid(), mb, NULL, 0) == 0)
		return 0;
	*set_errno = errno;
	if (control(22, getpid(), mb, NULL, 0) == 0)
		return 0;
	*inc_errno = errno;
	return -1;
}
*/
import "C"

import (
	"bytes"
	"context"
	"crypto/tls"
	"crypto/x509"
	_ "embed"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"

	"github.com/majd/ipatool/v2/internal/sap"
)

//go:embed apple-roots.pem
var appleRootsPEM []byte

const certificateHost = "s.mzstatic.com:443" // CertificateURL's

var config = sap.Config{
	SetupURL:       "https://fpinit.itunes.apple.com/v1/signSapSetup/legacy",
	CertificateURL: "https://s.mzstatic.com/sap/setupCert.plist",
	Version:        200,
	HardwareID:     []byte{0x02, 0x48, 0x4b, 0x49, 0x4f, 0x53}, // 0x02 + "HKIOS"
}

var (
	mu      sync.Mutex
	signer  sap.ActionSigner
	lastErr string
)

// installStandaloneHTTPTransport configures http.DefaultTransport so ipatool's
// internal SAP setup client verifies Apple's TLS certificates in pure Go
// against the embedded Apple/DigiCert public root CAs (avoiding Darwin's
// SecTrustEvaluateWithError -> com.apple.trustd XPC, which is unreachable from
// launchd's System session on iOS 27), and falls back to direct UDP DNS if
// system getaddrinfo fails.
func installStandaloneHTTPTransport() {
	pool := x509.NewCertPool()
	if !pool.AppendCertsFromPEM(appleRootsPEM) {
		log.Printf("sapd: warning: failed to parse embedded apple-roots.pem")
		return
	}
	baseDialer := &net.Dialer{
		Timeout:   15 * time.Second,
		KeepAlive: 30 * time.Second,
	}
	fallbackDNS := []string{"1.1.1.1:53", "8.8.8.8:53", "9.9.9.9:53"}
	dialContext := func(ctx context.Context, network, addr string) (net.Conn, error) {
		conn, err := baseDialer.DialContext(ctx, network, addr)
		if err == nil {
			return conn, nil
		}
		host, port, splitErr := net.SplitHostPort(addr)
		if splitErr != nil || net.ParseIP(host) != nil {
			return nil, err
		}
		for _, ns := range fallbackDNS {
			r := &net.Resolver{
				PreferGo: true,
				Dial: func(rctx context.Context, _, _ string) (net.Conn, error) {
					return (&net.Dialer{Timeout: 4 * time.Second}).DialContext(rctx, "udp", ns)
				},
			}
			ips, rerr := r.LookupIP(ctx, "ip4", host)
			if rerr != nil || len(ips) == 0 {
				continue
			}
			for _, ip := range ips {
				if c, derr := baseDialer.DialContext(ctx, "tcp4", net.JoinHostPort(ip.String(), port)); derr == nil {
					return c, nil
				}
			}
		}
		return nil, err
	}

	if dt, ok := http.DefaultTransport.(*http.Transport); ok {
		tr := dt.Clone()
		tr.DialContext = dialContext
		tr.TLSClientConfig = &tls.Config{
			RootCAs:    pool,
			MinVersion: tls.VersionTLS12,
		}
		http.DefaultTransport = tr
	} else {
		http.DefaultTransport = &http.Transport{
			DialContext:         dialContext,
			TLSHandshakeTimeout: 15 * time.Second,
			TLSClientConfig: &tls.Config{
				RootCAs:    pool,
				MinVersion: tls.VersionTLS12,
			},
		}
	}
}

var errOffline = errors.New("no way to Apple's servers yet")

// online says whether the host of the first setup request can be reached.
func online() bool {
	tr, ok := http.DefaultTransport.(*http.Transport)
	if !ok || tr.DialContext == nil {
		return true
	}
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	conn, err := tr.DialContext(ctx, "tcp", certificateHost)
	if err != nil {
		return false
	}
	_ = conn.Close()
	return true
}

// get returns a live signer, (re)building it if needed. The setup handshake talks to Apple, so it can
// fail transiently; callers retry via a fresh signer. The engine is built before the handshake's first request
// and thrown away when that fails (seconds of a core, 100 MB), so without a network it is not built at all.
func get() (sap.ActionSigner, error) {
	mu.Lock()
	defer mu.Unlock()
	if signer != nil {
		return signer, nil
	}
	if !online() {
		lastErr = errOffline.Error()
		return nil, errOffline
	}
	s, err := sap.NewSigner(context.Background(), config)
	if err != nil {
		lastErr = err.Error()
		return nil, err
	}
	signer = s
	lastErr = ""
	return signer, nil
}

func drop() {
	mu.Lock()
	if signer != nil {
		_ = signer.Close()
		signer = nil
	}
	mu.Unlock()
}

func sign(body []byte) ([]byte, error) {
	s, err := get()
	if err != nil {
		return nil, err
	}
	sig, err := s.Sign(body)
	if err != nil {
		// the engine may be wedged after a bad handshake; rebuild once and retry
		drop()
		s, err2 := get()
		if err2 != nil {
			return nil, err
		}
		return s.Sign(body)
	}
	return sig, nil
}

func handleSign(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST only", http.StatusMethodNotAllowed)
		return
	}
	body, err := io.ReadAll(r.Body)
	if err != nil {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}
	started := time.Now()
	sig, err := sign(body)
	if err != nil {
		log.Printf("sign(%d bytes) failed after %v: %v", len(body), time.Since(started).Round(time.Millisecond), err)
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	log.Printf("sign(%d bytes) -> signature %d bytes in %v", len(body), len(sig), time.Since(started).Round(time.Millisecond))
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Content-Length", strconv.Itoa(len(sig)))
	_, _ = w.Write(sig)
}

func handleHealth(w http.ResponseWriter, r *http.Request) {
	mu.Lock()
	ready := signer != nil
	errMsg := lastErr
	mu.Unlock()
	w.Header().Set("Content-Type", "application/json")
	_ = json.NewEncoder(w).Encode(map[string]any{
		"ready":      ready,
		"last_error": errMsg,
	})
}

func runProbe() int {
	client := &http.Client{Timeout: 15 * time.Second}
	rc := 0

	resp, err := client.Get("http://127.0.0.1:6969/")
	if err != nil {
		fmt.Printf("[FAIL] unixnu-anisetted (127.0.0.1:6969): %v\n", err)
		rc = 1
	} else {
		body, _ := io.ReadAll(resp.Body)
		_ = resp.Body.Close()
		if resp.StatusCode == http.StatusOK && strings.Contains(string(body), "X-Apple-I-MD") {
			fmt.Printf("[OK]   unixnu-anisetted (127.0.0.1:6969) returned live Anisette v3 headers\n")
		} else {
			fmt.Printf("[FAIL] unixnu-anisetted (127.0.0.1:6969) status=%d (no X-Apple-I-MD)\n", resp.StatusCode)
			rc = 1
		}
	}

	resp, err = client.Post("http://127.0.0.1:8099/sign", "application/octet-stream", bytes.NewReader([]byte("scion-healthcheck")))
	if err != nil {
		fmt.Printf("[FAIL] sapd (127.0.0.1:8099/sign): %v\n", err)
		rc = 1
	} else {
		body, _ := io.ReadAll(resp.Body)
		_ = resp.Body.Close()
		if resp.StatusCode == http.StatusOK && len(body) > 0 {
			fmt.Printf("[OK]   sapd (127.0.0.1:8099/sign) returned %d-byte Mescal signature\n", len(body))
		} else {
			fmt.Printf("[FAIL] sapd (127.0.0.1:8099/sign) status=%d err=%s\n", resp.StatusCode, strings.TrimSpace(string(body)))
			rc = 1
		}
	}
	return rc
}

// sapdMemoryLimitMB is sapd's own jetsam limit. On 20 Dec 2026 phone 1 (27.3) killed sapd-ios 239 times in an
// hour at launchd's 24 MB default, each time the SAP engine was built, so no request was ever signed.
const sapdMemoryLimitMB = 512

// consoleWriter copies each log line to the kernel console as well. sapd's own log is a file on the phone
// (/private/var/db/scion-sapd/sapd.log) that nothing off the phone can read on 27.3, so a signer that answers
// nothing was invisible. The console is opened per line, as the injected libraries do: it may not exist yet at
// boot, and a failure here is never an error.
type consoleWriter struct{}

func (consoleWriter) Write(p []byte) (int, error) {
	// Raw system calls, not os.OpenFile: an *os.File is handed to Go's poller, and a device the poller takes
	// but never reports writable would park the first log line for good (20 Dec, phone 1: the build with
	// os.OpenFile here printed nothing at all, not even its start-up line).
	if fd, err := syscall.Open("/dev/console", syscall.O_WRONLY|syscall.O_NONBLOCK, 0); err == nil {
		_, _ = syscall.Write(fd, append([]byte("sapd: "), p...))
		_ = syscall.Close(fd)
	}
	// Then the log file launchd gave as stderr, its result ignored. With io.MultiWriter(os.Stderr, console) a
	// stderr that fails or never returns kept every line from the console: two builds printed nothing there.
	_, _ = syscall.Write(2, p)
	return len(p), nil
}

func init() {
	C.sapd_mark(C.CString("sapd: stage 2: Go's runtime is up, the packages are initialised\n"))
}

func raiseMemoryLimit() {
	var setErrno, incErrno C.int
	if C.sapd_raise_memory_limit(C.uint32_t(sapdMemoryLimitMB), &setErrno, &incErrno) == 0 {
		log.Printf("sapd: memory limit raised to %d MB", sapdMemoryLimitMB)
		return
	}
	log.Printf("sapd: memory limit NOT raised to %d MB (set errno %d, increase errno %d, uid %d)",
		sapdMemoryLimitMB, int(setErrno), int(incErrno), os.Getuid())
}

// warmUp builds the signer before anybody asks for it. A phone can be without a network for days: that is asked about
// once a minute and is no attempt. Forty failures with a network, and it is left to the next /sign request.
func warmUp() {
	backoff, waiting := 10*time.Second, false
	for attempt := 1; attempt <= 40; {
		started := time.Now()
		_, err := get()
		switch {
		case err == nil:
			log.Printf("signer ready (attempt %d, %v)", attempt, time.Since(started).Round(time.Millisecond))
			return
		case errors.Is(err, errOffline):
			if !waiting {
				log.Printf("%v: the signer waits for a network", err)
			}
			waiting = true
		default:
			log.Printf("warm-up attempt %d failed after %v (will retry in %v): %v", attempt,
				time.Since(started).Round(time.Millisecond), backoff, err)
			waiting = false
			attempt++
		}
		time.Sleep(backoff)
		if backoff < time.Minute {
			backoff += 10 * time.Second
		}
	}
}

func main() {
	C.sapd_mark(C.CString("sapd: stage 3: main\n"))
	probe := flag.Bool("probe", false, "probe local unixnu-anisetted (6969) and sapd (8099) services and exit")
	flag.Parse()
	if *probe {
		os.Exit(runProbe())
	}

	// Listen first, warm in the background. On the phone sapd is started at boot, before the Wi-Fi is up, so
	// the SAP setup handshake (cert GET + setup POST) would block or fail here; doing it up front then kept
	// sapd from ever reaching ListenAndServe, and nothing answered 127.0.0.1:8099. The warm-up waits
	// until Wi-Fi + DHCP come up, and any /sign request also rebuilds the signer on demand.
	log.SetOutput(consoleWriter{})
	log.Printf("started (pid %d, uid %d)", os.Getpid(), os.Getuid())
	raiseMemoryLimit()
	installStandaloneHTTPTransport()
	// The SAP asset cache (CoreFP, storeagent) is a sibling directory, <dir of this binary>/sapd-home, so its
	// Library/Caches/ipatool/sap is where assets.Load reads. On the phone the boot job runner (init) forces a
	// fixed HOME=/var/mobile and cannot take a HOME= prefix, so sapd sets its own HOME here, before anything
	// reads os.UserCacheDir(). (Harmless on the host, where sapd is run from the build directory with the real
	// HOME; there the cache is ~/.cache, reached through the host HOME, which this only overrides to a sibling
	// that does not exist, so set it only when that sibling's cache is actually present.)
	if exe, err := os.Executable(); err == nil {
		home := filepath.Join(filepath.Dir(exe), "sapd-home")
		if _, err := os.Stat(filepath.Join(home, "Library", "Caches", "ipatool", "sap")); err == nil {
			os.Setenv("HOME", home)
		}
	}
	go warmUp()
	http.HandleFunc("/sign", handleSign)
	http.HandleFunc("/health", handleHealth)
	const addr = "127.0.0.1:8099"
	log.Printf("sapd: listening on %s", addr)
	log.Fatal(http.ListenAndServe(addr, nil))
}
