package update

import (
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestAudioProgressMeasuresTimeWithNoStop(t *testing.T) {
	const invalid = -1
	const noCheck = -2
	tests := map[string]struct {
		counts []int
		want   time.Duration
	}{
		"audio runs":                 {[]int{750, 1500, 2250, 3000}, 3 * time.Second},
		"same telemetry two times":   {[]int{750, 750, 1500, 1500, 2250}, 4 * time.Second},
		"audio does not run":         {[]int{750, 750, 750, 750, 750, 750, 750}, 0},
		"audio stops":                {[]int{750, 1500, 1500, 1500, 1500, 1500}, 0},
		"slow checks":                {[]int{750, 1500, noCheck, noCheck, noCheck, 4500}, 5 * time.Second},
		"engine starts again":        {[]int{750, 1500, 2250, 10, 760}, time.Second},
		"telemetry is not available": {[]int{750, 1500, invalid}, 0},
		"first valid telemetry":      {[]int{invalid, 750}, 0},
		"audio after no telemetry":   {[]int{invalid, invalid, 750, 1500}, time.Second},
	}
	for name, test := range tests {
		t.Run(name, func(t *testing.T) {
			var progress audioProgress
			var got time.Duration
			for second, count := range test.counts {
				if count == noCheck {
					continue
				}
				got = progress.observe(uint64(max(count, 0)), count != invalid, time.Unix(int64(second), 0))
			}
			if got != test.want {
				t.Fatalf("got %s, want %s", got, test.want)
			}
		})
	}
}

func TestReadCallbackCount(t *testing.T) {
	path := filepath.Join(t.TempDir(), "telemetry")
	if _, err := readCallbackCount(path); err == nil {
		t.Fatal("a missing file has no count")
	}
	for content, valid := range map[string]bool{"callbacks=42 over=0\n": true, "over=0 max=1ms\n": false, "callbacks=x\n": false, "": false} {
		if err := os.WriteFile(path, []byte(content), 0o600); err != nil {
			t.Fatal(err)
		}
		if count, err := readCallbackCount(path); (err == nil) != valid || (valid && count != 42) {
			t.Fatalf("%q: count=%d err=%v", content, count, err)
		}
	}
}
