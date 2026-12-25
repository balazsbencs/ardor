package config

import (
	"strings"
	"testing"
)

func TestCloudIsDisabledByDefault(t *testing.T) {
	setBaseEnvironment(t)
	cfg, err := LoadFromEnv()
	if err != nil {
		t.Fatal(err)
	}
	if cfg.CloudEnabled || cfg.CloudRemoteMutationsEnabled {
		t.Fatalf("cloud flags unexpectedly enabled: %+v", cfg)
	}
}

func TestCloudRequiresHTTPSOrigin(t *testing.T) {
	setBaseEnvironment(t)
	t.Setenv("ARDOR_CLOUD_ENABLED", "on")
	t.Setenv("ARDOR_CLOUD_URL", "http://control.example.test")
	if _, err := LoadFromEnv(); err == nil || !strings.Contains(err.Error(), "HTTPS origin") {
		t.Fatalf("error = %v, want HTTPS origin error", err)
	}
	t.Setenv("ARDOR_CLOUD_URL", "https://control.example.test")
	cfg, err := LoadFromEnv()
	if err != nil {
		t.Fatal(err)
	}
	if !cfg.CloudEnabled {
		t.Fatal("cloud should be enabled")
	}
}

func TestRemoteMutationsRequireCloudConnection(t *testing.T) {
	setBaseEnvironment(t)
	t.Setenv("ARDOR_CLOUD_REMOTE_MUTATIONS", "on")
	if _, err := LoadFromEnv(); err == nil || !strings.Contains(err.Error(), "requires") {
		t.Fatalf("error = %v, want cloud dependency error", err)
	}
	t.Setenv("ARDOR_CLOUD_ENABLED", "on")
	t.Setenv("ARDOR_CLOUD_URL", "https://control.example.test")
	cfg, err := LoadFromEnv()
	if err != nil || !cfg.CloudRemoteMutationsEnabled {
		t.Fatalf("remote mutations were not enabled: cfg=%+v err=%v", cfg, err)
	}
}

func TestCloudFlagsAreStrict(t *testing.T) {
	setBaseEnvironment(t)
	t.Setenv("ARDOR_CLOUD_ENABLED", "yes")
	if _, err := LoadFromEnv(); err == nil || !strings.Contains(err.Error(), "must be on or off") {
		t.Fatalf("error = %v, want strict flag error", err)
	}
}

func TestRuntimeDirDefaultsUnderDataRootAndAcceptsOverride(t *testing.T) {
	setBaseEnvironment(t)
	t.Setenv("ARDOR_DATA_ROOT", "/var/lib/ardor")
	t.Setenv("ARDOR_RUNTIME_DIR", "")
	cfg, err := LoadFromEnv()
	if err != nil {
		t.Fatal(err)
	}
	if got := cfg.ResolvedRuntimeDir(); got != "/var/lib/ardor/runtime" {
		t.Fatalf("ResolvedRuntimeDir() = %q, want /var/lib/ardor/runtime", got)
	}
	t.Setenv("ARDOR_RUNTIME_DIR", "/run/ardor-pedal")
	cfg, err = LoadFromEnv()
	if err != nil {
		t.Fatal(err)
	}
	if got := cfg.ResolvedRuntimeDir(); got != "/run/ardor-pedal" {
		t.Fatalf("ResolvedRuntimeDir() = %q, want /run/ardor-pedal", got)
	}
}

func setBaseEnvironment(t *testing.T) {
	t.Helper()
	t.Setenv("ARDOR_API_AUTH", "off")
	t.Setenv("ARDOR_API_PORT", "8080")
	t.Setenv("ARDOR_CLOUD_ENABLED", "")
	t.Setenv("ARDOR_CLOUD_URL", "")
	t.Setenv("ARDOR_CLOUD_REMOTE_MUTATIONS", "")
	t.Setenv("ARDOR_MDNS", "off")
}

func TestInvalidTone3000ConfigurationFailsBeforeSupervision(t *testing.T) {
	setBaseEnvironment(t)
	t.Setenv("TONE3000_BASE_URL", "http://example.test")
	t.Setenv("TONE3000_CLIENT_ID", "enabled")
	if _, err := LoadFromEnv(); err == nil || !strings.Contains(err.Error(), "TONE3000_BASE_URL") {
		t.Fatalf("invalid origin: %v", err)
	}
	t.Setenv("TONE3000_CLIENT_ID", "")
	if _, err := LoadFromEnv(); err != nil {
		t.Fatal(err)
	}
}
