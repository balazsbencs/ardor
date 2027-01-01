package main

import (
	"context"
	"errors"
	"fmt"
	"log"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"runtime"
	"syscall"
	"time"

	"ardor.local/managerd/internal/backup"
	"ardor.local/managerd/internal/buildinfo"
	"ardor.local/managerd/internal/cloudagent"
	"ardor.local/managerd/internal/config"
	"ardor.local/managerd/internal/deviceclaim"
	"ardor.local/managerd/internal/deviceidentity"
	"ardor.local/managerd/internal/discovery"
	"ardor.local/managerd/internal/eventlog"
	"ardor.local/managerd/internal/server"
	"ardor.local/managerd/internal/supervise"
	"ardor.local/managerd/internal/timesync"
	"ardor.local/managerd/internal/update"
	"ardor.local/managerd/internal/upload"
	"ardor.local/managerd/internal/webui"
)

// startEventLog keeps the messages of this process and of the server that it
// supervises. The manager is more important than its log.
func startEventLog(ctx context.Context, path string) {
	active, err := eventlog.Start(path)
	if err != nil {
		log.Printf("start the event log: %v", err)
	}
	if active {
		log.Print("manager start")
		go eventlog.Limit(ctx, path, eventlog.MaxBytes, time.Minute)
	}
}

func main() {
	if len(os.Args) == 2 && os.Args[1] == "--version" {
		fmt.Printf("ardor-managerd %s (%s) updater %s\n", buildinfo.Version, buildinfo.Commit, update.UpdaterVersion)
		return
	}
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()
	cfg, err := config.LoadFromEnv()
	// A new start does not repair a bad configuration, so check it first.
	if err != nil {
		log.Fatal(err)
	}
	startEventLog(ctx, filepath.Join(cfg.SystemRoot, "logs", "managerd.log"))
	if supervise.Wanted() {
		if err := supervise.Self(ctx, supervise.Options{}); err != nil {
			log.Fatalf("supervise the manager: %v", err)
		}
		return
	}
	info, err := buildinfo.Load(cfg.ActiveReleaseManifest, cfg.BaseReleaseMetadata)
	if err != nil {
		log.Fatalf("load release metadata: %v", err)
	}
	cfg.SoftwareVersion = info.SoftwareVersion
	cfg.BuildCommit = info.BuildCommit
	cfg.BaseSystemVersion = info.BaseVersion
	cfg.UpdaterVersion = info.UpdaterVersion
	if err := backup.Recover(cfg.DataRoot); err != nil {
		// Presets can still be usable, so keep the manager available.
		log.Printf("recover interrupted backup restore: %v", err)
	}
	if err := upload.RemoveStale(cfg.DataRoot); err != nil {
		log.Printf("remove interrupted uploads: %v", err)
	}

	// Enable the power control on the appliance image.
	if runtime.GOOS == "linux" && runtime.GOARCH == "arm64" {
		if _, err := os.Stat(cfg.BaseReleaseMetadata); err == nil {
			if _, err := os.Stat("/sbin/reboot"); err == nil {
				cfg.RebootExecutable = "/sbin/reboot"
			}
		}
	}
	go timesync.Run(ctx, log.Default())
	identity, err := deviceidentity.LoadOrCreate(cfg.DataRoot)
	if err != nil {
		log.Fatalf("load device identity: %v", err)
	}
	if cfg.DiscoveryEnabled {
		go func() {
			if err := discovery.Run(ctx, identity.DeviceID, cfg.Port, log.Default()); err != nil && ctx.Err() == nil {
				log.Printf("ardor local discovery unavailable: %v", err)
			}
		}()
	}
	if cfg.CloudEnabled {
		claimGate, err := deviceclaim.NewFileGate(cfg.DataRoot)
		if err != nil {
			log.Fatalf("configure physical claim gate: %v", err)
		}
		go claimGate.Run(ctx)
		agent, err := cloudagent.New(cloudagent.Config{
			BaseURL: cfg.CloudURL, ClaimGate: claimGate, DataRoot: cfg.DataRoot,
			RuntimeDir:             cfg.ResolvedRuntimeDir(),
			RemoteMutationsEnabled: cfg.CloudRemoteMutationsEnabled,
		}, identity)
		if err != nil {
			log.Fatalf("configure cloud agent: %v", err)
		}
		go agent.Run(ctx)
		log.Printf("ardor cloud connection enabled (remote mutations=%t)", cfg.CloudRemoteMutationsEnabled)
	}
	addr := server.ListenAddress(cfg)
	log.Printf("ardor-managerd listening on %s dataRoot=%s runtimeDir=%s auth=%t", addr, cfg.DataRoot, cfg.ResolvedRuntimeDir(), cfg.AuthEnabled)
	handler, err := server.Build(ctx, cfg, webui.Files())
	if err != nil {
		log.Fatal(err)
	}
	httpServer := &http.Server{Addr: addr, Handler: handler, ReadHeaderTimeout: 10 * time.Second}
	go func() {
		<-ctx.Done()
		shutdownContext, cancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer cancel()
		_ = httpServer.Shutdown(shutdownContext)
	}()
	if err := httpServer.ListenAndServe(); err != nil && !errors.Is(err, http.ErrServerClosed) {
		log.Fatal(err)
	}
}
