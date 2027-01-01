// Package supervise starts the manager again after a crash.
//
// The init script of the pedal starts the manager one time only, and it is on
// the read-only root filesystem. The supervision is thus in the manager binary,
// so that an update of the software can also deliver it.
package supervise

import (
	"context"
	"errors"
	"log"
	"os"
	"os/exec"
	"runtime"
	"syscall"
	"time"
)

// childVariable tells a process that it is the supervised server.
const childVariable = "ARDOR_MANAGERD_SUPERVISED"

// Options has useful values for each zero field.
type Options struct {
	// MinDelay is the pause after the first crash. It doubles up to MaxDelay.
	MinDelay, MaxDelay time.Duration
	// StableAfter is the run time that resets the pause.
	StableAfter time.Duration
	// StopTimeout is the time for a correct stop before a forced stop.
	StopTimeout time.Duration
	Logger      *log.Logger
}

func (o Options) withDefaults() Options {
	if o.MinDelay == 0 {
		o.MinDelay = time.Second
	}
	if o.MaxDelay == 0 {
		o.MaxDelay = 30 * time.Second
	}
	if o.StableAfter == 0 {
		o.StableAfter = time.Minute
	}
	if o.StopTimeout == 0 {
		o.StopTimeout = 8 * time.Second
	}
	if o.Logger == nil {
		o.Logger = log.Default()
	}
	return o
}

// Wanted reports whether this process must supervise a server. Call it one time,
// at the start. The value "off" of ARDOR_MANAGERD_SUPERVISE disables the
// supervision.
//
// In the server, Wanted removes the mark of the supervisor from the environment.
// The updater inherits that environment and starts the next manager with it.
func Wanted() bool {
	_, supervised := os.LookupEnv(childVariable)
	_ = os.Unsetenv(childVariable) // It fails only for an invalid name.
	return runtime.GOOS == "linux" && !supervised && os.Getenv("ARDOR_MANAGERD_SUPERVISE") != "off"
}

// Self runs this program again as the server until ctx ends.
func Self(ctx context.Context, options Options) error {
	executable, err := os.Executable()
	if err != nil {
		return err
	}
	return Run(ctx, options, func() *exec.Cmd {
		command := exec.Command(executable, os.Args[1:]...)
		command.Env = append(os.Environ(), childVariable+"=1")
		command.Stdin, command.Stdout, command.Stderr = os.Stdin, os.Stdout, os.Stderr
		return command
	})
}

// Run starts the command again after each exit until ctx ends. It returns after
// the command stopped.
func Run(ctx context.Context, options Options, newCommand func() *exec.Cmd) error {
	options = options.withDefaults()
	// Linux stops the child when the thread that started it ends.
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	delay := options.MinDelay
	for ctx.Err() == nil {
		command := newCommand()
		stopWithParent(command)
		startedAt := time.Now()
		err := runOnce(ctx, command, options.StopTimeout)
		if ctx.Err() != nil {
			return nil
		}
		if time.Since(startedAt) >= options.StableAfter {
			delay = options.MinDelay
		}
		options.Logger.Printf("manager stopped (%v), new start in %s", err, delay)
		select {
		case <-ctx.Done():
		case <-time.After(delay):
		}
		delay = min(2*delay, options.MaxDelay)
	}
	return nil
}

func runOnce(ctx context.Context, command *exec.Cmd, stopTimeout time.Duration) error {
	if err := command.Start(); err != nil {
		return err
	}
	exited := make(chan error, 1)
	go func() { exited <- command.Wait() }()
	select {
	case err := <-exited:
		return err
	case <-ctx.Done():
	}
	signalErr := command.Process.Signal(syscall.SIGTERM)
	select {
	case err := <-exited:
		return err
	case <-time.After(stopTimeout):
		return errors.Join(signalErr, command.Process.Kill(), <-exited)
	}
}
