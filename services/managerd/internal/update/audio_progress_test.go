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
		"same telemetry two times":   {[]int{750, 750, 2250, 2250, 3750}, 4 * time.Second},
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
				got = progress.observe(audioSample{uint64(max(count, 0)), 1330 * time.Microsecond}, count != invalid, time.Unix(int64(second), 0))
			}
			if got != test.want {
				t.Fatalf("got %s, want %s", got, test.want)
			}
		})
	}
}

func TestReadAudioSample(t *testing.T) {
	path := filepath.Join(t.TempDir(), "telemetry")
	if _, err := readAudioSample(path); err == nil {
		t.Fatal("a missing file has no count")
	}
	for content, valid := range map[string]bool{"callbacks=42 over=0 budget=1.33ms\n": true, "callbacks=42 budget=5s": false, "callbacks=42": false, "over=0 max=1ms\n": false, "callbacks=x\n": false, "": false} {
		if err := os.WriteFile(path, []byte(content), 0o600); err != nil {
			t.Fatal(err)
		}
		if sample, err := readAudioSample(path); (err == nil) != valid || (valid && sample.callbacks != 42) {
			t.Fatalf("%q: sample=%v err=%v", content, sample, err)
		}
	}
}

func TestAudioRateTracksConfiguredQuantum(t *testing.T) {
	for _, frames := range []int{32, 64, 128} {
		for _, fraction := range []int{100, 90, 30} {
			var progress audioProgress
			var elapsed time.Duration
			for second := 0; second <= 10; second++ {
				sample := audioSample{uint64(second * 48000 / frames * fraction / 100), time.Second * time.Duration(frames) / 48000}
				elapsed = progress.observe(sample, true, time.Unix(int64(second), 0))
			}
			if (elapsed >= stablePeriod) != (fraction >= 80) {
				t.Errorf("%d frames, %d%%: %s", frames, fraction, elapsed)
			}
		}
	}
}
