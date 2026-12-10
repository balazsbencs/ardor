import { act, renderHook } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";

import type { PreviewConnection } from "../../api/preview";
import type { ManagerTransport } from "../../api/transport";
import type { Preset } from "../../api/types";
import { useLivePreview } from "./useLivePreview";

const preset: Preset = {
  version: 1, name: "Preview", routing: "serial",
  global: { inputGainDb: 0, outputGainDb: 0, safetyLimitDb: -1 }, blocks: [],
};

function setup() {
  const connection = {
    begin: vi.fn(async () => undefined), update: vi.fn(async (_preset: Preset) => undefined),
    checkpoint: vi.fn(async (_revision: string) => undefined), stop: vi.fn(async () => undefined),
    onEnded: undefined as ((message: string) => void) | undefined,
  };
  const client = { openPreview: vi.fn(async () => connection as unknown as PreviewConnection) } as unknown as ManagerTransport;
  const input = { client, available: true, bank: 0, slot: 0, loadId: 1, revision: "saved-1", present: preset };
  const hook = renderHook((props) => useLivePreview(props), { initialProps: input });
  return { ...hook, connection, input };
}

afterEach(() => vi.useRealTimers());

describe("live preview lifecycle", () => {
  it("coalesces slider changes and sends undo through the same path", async () => {
    vi.useFakeTimers();
    const { result, rerender, connection, input } = setup();
    await act(async () => { await result.current.toggle(); });
    expect(connection.begin).toHaveBeenCalledWith(0, 0, "saved-1");
    expect(result.current.active).toBe(true);
    for (const outputGainDb of [-3, -6, -12])
      rerender({ ...input, present: { ...preset, global: { ...preset.global, outputGainDb } } });
    await act(async () => { await vi.advanceTimersByTimeAsync(40); });
    expect(connection.update).toHaveBeenCalledTimes(2);
    expect(connection.update.mock.lastCall?.[0].global.outputGainDb).toBe(-12);
    rerender(input);
    await act(async () => { await vi.advanceTimersByTimeAsync(40); });
    expect(connection.update.mock.lastCall?.[0].global.outputGainDb).toBe(0);
    const updatesBeforeDrag = connection.update.mock.calls.length;
    for (let step = 1; step <= 12; ++step) {
      rerender({ ...input, present: { ...preset, global: { ...preset.global, outputGainDb: -step } } });
      await act(async () => { await vi.advanceTimersByTimeAsync(10); });
    }
    expect(connection.update.mock.calls.length).toBeGreaterThan(updatesBeforeDrag + 1);
  });

  it("flushes the submitted draft before checkpointing its saved revision", async () => {
    const { result, connection } = setup();
    await act(async () => { await result.current.toggle(); });
    const submitted = { ...preset, global: { ...preset.global, outputGainDb: -9 } };
    await act(async () => { await result.current.prepareSave(submitted); });
    expect(connection.update.mock.lastCall?.[0]).toEqual(submitted);
    await act(async () => { await result.current.saved("saved-2"); });
    expect(connection.checkpoint).toHaveBeenCalledWith("saved-2");
    expect(result.current.active).toBe(true);
  });

  it("stops when the engine rejects a structural edit", async () => {
    vi.useFakeTimers();
    const { result, rerender, connection, input } = setup();
    await act(async () => { await result.current.toggle(); });
    connection.update.mockRejectedValueOnce(new Error("This change requires Save and load"));
    rerender({ ...input, present: { ...preset, routing: "wdw" } });
    await act(async () => { await vi.advanceTimersByTimeAsync(40); });
    expect(result.current.active).toBe(false);
    expect(result.current.message).toMatch(/Save and load/);
    expect(connection.stop).toHaveBeenCalled();
  });

  it("ends the old session when another preset is opened", async () => {
    const { result, rerender, connection, input } = setup();
    await act(async () => { await result.current.toggle(); });
    rerender({ ...input, loadId: 2 });
    expect(result.current.active).toBe(false);
    expect(connection.stop).toHaveBeenCalled();
  });

  it("reports interruption and requires a new start", async () => {
    const { result, connection } = setup();
    await act(async () => { await result.current.toggle(); });
    act(() => connection.onEnded?.("The pedal changed presets"));
    expect(result.current.active).toBe(false);
    expect(result.current.message).toBe("The pedal changed presets");
  });
});
