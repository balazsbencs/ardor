package update

import (
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"encoding/base64"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

type roundTripFunc func(*http.Request) (*http.Response, error)

func (function roundTripFunc) RoundTrip(request *http.Request) (*http.Response, error) {
	return function(request)
}

func TestDiscoverVerifiesAndSelectsExactReleaseAssets(t *testing.T) {
	publicKey, privateKey, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	manifest := validManifest()
	manifestBytes, _ := json.Marshal(manifest)
	signature := base64.StdEncoding.EncodeToString(ed25519.Sign(privateKey, manifestBytes))
	prefix := "ardor-device-0.1.24-linux-aarch64"
	release, _ := json.Marshal(map[string]any{
		"tag_name": "v0.1.24", "html_url": "https://github.com/balazsbencs/ardor/releases/tag/v0.1.24",
		"body": "Safe update", "draft": false, "prerelease": false,
		"assets": []map[string]any{
			{"name": prefix + ".tar.gz", "size": int64(30), "browser_download_url": assetURL("v0.1.24", prefix+".tar.gz")},
			{"name": prefix + ".manifest.json", "size": len(manifestBytes), "browser_download_url": assetURL("v0.1.24", prefix+".manifest.json")},
			{"name": prefix + ".manifest.sig", "size": len(signature), "browser_download_url": assetURL("v0.1.24", prefix+".manifest.sig")},
		},
	})
	client := &http.Client{Transport: roundTripFunc(func(request *http.Request) (*http.Response, error) {
		body := release
		if strings.HasSuffix(request.URL.Path, ".manifest.json") {
			body = manifestBytes
		} else if strings.HasSuffix(request.URL.Path, ".manifest.sig") {
			body = []byte(signature)
		}
		return &http.Response{StatusCode: http.StatusOK, Body: io.NopCloser(strings.NewReader(string(body))), Header: make(http.Header)}, nil
	})}
	selection, err := (ReleaseClient{HTTPClient: client, LatestURL: "https://api.github.test/latest"}).Discover(
		context.Background(), publicKey, "0.1.23", "0.1.23",
	)
	if err != nil {
		t.Fatal(err)
	}
	if selection.Version != "0.1.24" || selection.BundleSHA256 != manifest.Bundle.SHA256 || selection.ReflashRequired {
		t.Fatalf("unexpected selection: %+v", selection)
	}
}

func TestDiscoverRejectsAlteredManifest(t *testing.T) {
	publicKey, privateKey, _ := ed25519.GenerateKey(rand.Reader)
	manifest := validManifest()
	manifestBytes, _ := json.Marshal(manifest)
	signature := base64.StdEncoding.EncodeToString(ed25519.Sign(privateKey, manifestBytes))
	manifestBytes = append(manifestBytes, ' ')
	prefix := "ardor-device-0.1.24-linux-aarch64"
	release, _ := json.Marshal(map[string]any{
		"tag_name": "v0.1.24", "html_url": "https://github.com/balazsbencs/ardor/releases/tag/v0.1.24",
		"draft": false, "prerelease": false,
		"assets": []map[string]any{
			{"name": prefix + ".tar.gz", "size": int64(30), "browser_download_url": assetURL("v0.1.24", prefix+".tar.gz")},
			{"name": prefix + ".manifest.json", "size": len(manifestBytes), "browser_download_url": assetURL("v0.1.24", prefix+".manifest.json")},
			{"name": prefix + ".manifest.sig", "size": len(signature), "browser_download_url": assetURL("v0.1.24", prefix+".manifest.sig")},
		},
	})
	client := &http.Client{Transport: roundTripFunc(func(request *http.Request) (*http.Response, error) {
		body := release
		if strings.HasSuffix(request.URL.Path, ".manifest.json") {
			body = manifestBytes
		} else if strings.HasSuffix(request.URL.Path, ".manifest.sig") {
			body = []byte(signature)
		}
		return &http.Response{StatusCode: http.StatusOK, Body: io.NopCloser(strings.NewReader(string(body))), Header: make(http.Header)}, nil
	})}
	if _, err := (ReleaseClient{HTTPClient: client, LatestURL: "https://api.github.test/latest"}).Discover(
		context.Background(), publicKey, "0.1.23", "0.1.23",
	); err == nil {
		t.Fatal("altered signed manifest was accepted")
	}
}

func assetURL(tag, name string) string {
	return "https://github.com/balazsbencs/ardor/releases/download/" + tag + "/" + name
}

func TestBetaOptInAndReturnToStable(t *testing.T) {
	publicKey, privateKey, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	dataRoot := t.TempDir()
	keyPath := filepath.Join(dataRoot, "update.pub")
	if err := os.WriteFile(keyPath, []byte(base64.StdEncoding.EncodeToString(publicKey)), 0o600); err != nil {
		t.Fatal(err)
	}
	assets := map[string][]byte{}
	makeRelease := func(version string, beta bool) githubRelease {
		t.Helper()
		manifest := validManifest()
		manifest.Version = version
		manifest.Tag = "v" + version
		prefix := "ardor-device-" + version + "-linux-aarch64"
		manifest.Bundle.Name = prefix + ".tar.gz"
		manifestBytes, err := json.Marshal(manifest)
		if err != nil {
			t.Fatal(err)
		}
		signature := []byte(base64.StdEncoding.EncodeToString(ed25519.Sign(privateKey, manifestBytes)))
		release := githubRelease{TagName: manifest.Tag, Prerelease: beta}
		for name, payload := range map[string][]byte{
			manifest.Bundle.Name:      make([]byte, manifest.Bundle.Size),
			prefix + ".manifest.json": manifestBytes,
			prefix + ".manifest.sig":  signature,
		} {
			asset := githubAsset{
				Name: name, Size: int64(len(payload)),
				BrowserDownloadURL: assetURL(manifest.Tag, name),
			}
			release.Assets = append(release.Assets, asset)
			assets[asset.BrowserDownloadURL] = payload
		}
		return release
	}
	stable := makeRelease("0.1.1000000", false)
	beta := makeRelease("0.1.1000001", true)
	draft := makeRelease("0.1.1000003", true)
	draft.Draft = true
	unrelated := makeRelease("0.2.0", true)
	recentRequests := 0
	client := &http.Client{Transport: roundTripFunc(func(request *http.Request) (*http.Response, error) {
		var body []byte
		switch request.URL.Path {
		case "/latest":
			body, _ = json.Marshal(stable)
		case "/recent":
			recentRequests++
			body, _ = json.Marshal([]githubRelease{draft, unrelated, beta})
		default:
			body = assets[request.URL.String()]
		}
		return &http.Response{StatusCode: http.StatusOK, Body: io.NopCloser(strings.NewReader(string(body)))}, nil
	})}
	config := ManagerConfig{
		DataRoot: dataRoot, PublicKeyPath: keyPath, InstalledVersion: "0.1.24", BaseVersion: "0.1.24",
		ReleaseClient: ReleaseClient{HTTPClient: client, LatestURL: "https://api.github.test/latest", RecentURL: "https://api.github.test/recent"},
	}
	manager := NewManager(config)
	ctx := context.Background()
	status, err := manager.Check(ctx)
	if err != nil || status.Available == nil || status.Available.Tag != stable.TagName || recentRequests != 0 {
		t.Fatalf("stable check: %+v, %v, recent requests %d", status, err, recentRequests)
	}
	if _, err := manager.SetBetaEnabled(true); err != nil {
		t.Fatal(err)
	}
	manager = NewManager(config)
	status, err = manager.Check(ctx)
	if err != nil || status.Available == nil || status.Available.Tag != beta.TagName || !PublicStatus(status).Available.Prerelease {
		t.Fatalf("beta check: %+v, %v", status, err)
	}
	if _, err := manager.SetBetaEnabled(false); err != nil {
		t.Fatal(err)
	}
	if _, _, err := manager.PrepareInstall(beta.TagName[1:]); err == nil {
		t.Fatal("beta install accepted after opting out")
	}
	if NewManager(config).Status().BetaEnabled {
		t.Fatal("beta opt-out was lost after restart")
	}
	config.InstalledVersion = beta.TagName[1:]
	if _, err := config.ReleaseClient.Discover(ctx, publicKey, config.InstalledVersion, config.BaseVersion); !errors.Is(err, ErrNoNewerVersion) {
		t.Fatalf("expected no downgrade to stable, got %v", err)
	}
	stable = makeRelease("0.1.1000002", false)
	status, err = NewManager(config).Check(ctx)
	if err != nil || status.Available == nil || status.Available.Tag != stable.TagName {
		t.Fatalf("stable after beta: %+v, %v", status, err)
	}
}
