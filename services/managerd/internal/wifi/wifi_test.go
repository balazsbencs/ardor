package wifi

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestSaveAndReadSettingsWithoutExposingPassword(t *testing.T) {
	dataRoot := t.TempDir()
	store := NewStore(dataRoot, "", "")
	password := `backstage"wifi`

	settings, err := store.Save(Update{SSID: "Ardor Stage", Password: &password, Country: "hu"})
	if err != nil {
		t.Fatal(err)
	}
	if !settings.Configured || settings.SSID != "Ardor Stage" || settings.Country != "HU" {
		t.Fatalf("settings=%+v", settings)
	}

	body, err := os.ReadFile(filepath.Join(dataRoot, "wifi", "wpa_supplicant.conf"))
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(body), `ssid="Ardor Stage"`) || !strings.Contains(string(body), `psk="backstage\"wifi"`) {
		t.Fatalf("config=%s", body)
	}
	info, err := os.Stat(filepath.Join(dataRoot, "wifi", "wpa_supplicant.conf"))
	if err != nil {
		t.Fatal(err)
	}
	if info.Mode().Perm() != 0o600 {
		t.Fatalf("mode=%o", info.Mode().Perm())
	}

	read, err := store.Get()
	if err != nil {
		t.Fatal(err)
	}
	if read.SSID != "Ardor Stage" || read.Country != "HU" {
		t.Fatalf("read=%+v", read)
	}
}

func TestSaveKeepsExistingPasswordWhenOmitted(t *testing.T) {
	dataRoot := t.TempDir()
	store := NewStore(dataRoot, "", "")
	password := "original-secret"
	if _, err := store.Save(Update{SSID: "First", Password: &password, Country: "HU"}); err != nil {
		t.Fatal(err)
	}
	if _, err := store.Save(Update{SSID: "Renamed", Country: "DE"}); err != nil {
		t.Fatal(err)
	}
	body, err := os.ReadFile(filepath.Join(dataRoot, "wifi", "wpa_supplicant.conf"))
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(body), `psk="original-secret"`) {
		t.Fatalf("password was not preserved: %s", body)
	}
}

func TestSaveRejectsInvalidSettings(t *testing.T) {
	store := NewStore(t.TempDir(), "", "")
	short := "short"
	if _, err := store.Save(Update{SSID: "Ardor", Password: &short, Country: "HU"}); err == nil {
		t.Fatal("expected short password to fail")
	}
	valid := "long-enough"
	if _, err := store.Save(Update{SSID: "", Password: &valid, Country: "HU"}); err == nil {
		t.Fatal("expected empty SSID to fail")
	}
	if _, err := store.Save(Update{SSID: "Ardor", Password: &valid, Country: "HUN"}); err == nil {
		t.Fatal("expected invalid country to fail")
	}
}

func TestDefaultAndWorldCountryCode(t *testing.T) {
	store := NewStore(t.TempDir(), "", "")
	initial, err := store.Get()
	if err != nil {
		t.Fatal(err)
	}
	if initial.Country != "00" {
		t.Fatalf("expected default country 00, got %q", initial.Country)
	}
	pw := "long-enough"
	saved, err := store.Save(Update{SSID: "GlobalStage", Password: &pw, Country: "00"})
	if err != nil {
		t.Fatal(err)
	}
	if saved.Country != "00" {
		t.Fatalf("expected saved country 00, got %q", saved.Country)
	}
}

func TestForgetRemovesSavedConfig(t *testing.T) {
	dataRoot := t.TempDir()
	store := NewStore(dataRoot, "", "")
	password := "original-secret"
	if _, err := store.Save(Update{SSID: "Studio", Password: &password, Country: "DE"}); err != nil {
		t.Fatal(err)
	}
	after, err := store.Forget()
	if err != nil {
		t.Fatal(err)
	}
	if after.Configured || after.Country != "DE" || after.Status != "disconnected" {
		t.Fatalf("after=%+v", after)
	}
	if _, err := os.Stat(filepath.Join(dataRoot, "wifi", "wpa_supplicant.conf")); !os.IsNotExist(err) {
		t.Fatalf("expected config file to be removed, err=%v", err)
	}
}

func TestParseScanResultsDeduplicatesAndSortsBySignal(t *testing.T) {
	raw := strings.Join([]string{
		"bssid / frequency / signal level / flags / ssid",
		"aa:bb:cc:dd:ee:01\t2437\t-78\t[WPA2-PSK-CCMP][ESS]\tStudio-5GHz",
		"aa:bb:cc:dd:ee:02\t5180\t-54\t[WPA2-PSK-CCMP][ESS]\tStudio-5GHz",
		"aa:bb:cc:dd:ee:03\t5220\t-66\t[WPA2-SAE-CCMP][ESS]\tFOH-StageNet",
		"aa:bb:cc:dd:ee:04\t2412\t-80\t[ESS]\tVenue-Guest",
		"aa:bb:cc:dd:ee:05\t2412\t-45\t[WPA2-PSK-CCMP][ESS]\t",
	}, "\n")
	networks := parseScanResults(raw)
	if len(networks) != 3 {
		t.Fatalf("len=%d networks=%+v", len(networks), networks)
	}
	if networks[0].SSID != "Studio-5GHz" || networks[0].SignalDbm != -54 || networks[0].FrequencyMhz != 5180 || networks[0].Security != "WPA2" {
		t.Fatalf("first=%+v", networks[0])
	}
	if networks[1].SSID != "FOH-StageNet" || networks[1].Security != "WPA3" {
		t.Fatalf("second=%+v", networks[1])
	}
	if networks[2].SSID != "Venue-Guest" || networks[2].Security != "OPEN" {
		t.Fatalf("third=%+v", networks[2])
	}
}
