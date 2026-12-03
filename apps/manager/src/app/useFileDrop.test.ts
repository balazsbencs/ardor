import { act, renderHook } from "@testing-library/react";
import { expect, it, vi } from "vitest";

import { useFileDrop } from "./useFileDrop";

function dragEvent(type: string, files: File[] = [], types = ["Files"]) {
  const event = new Event(type, { bubbles: true, cancelable: true }) as DragEvent;
  Object.defineProperty(event, "dataTransfer", { value: { types, files } });
  return event;
}

it("reports dragging and hands over dropped files", () => {
  const onFiles = vi.fn();
  const { result } = renderHook(() => useFileDrop(onFiles));
  act(() => { window.dispatchEvent(dragEvent("dragenter")); });
  expect(result.current).toBe(true);
  const file = new File(["x"], "A.nam");
  act(() => { window.dispatchEvent(dragEvent("drop", [file])); });
  expect(onFiles).toHaveBeenCalledWith([file]);
  expect(result.current).toBe(false);
});

it("ignores drags that carry no files", () => {
  const onFiles = vi.fn();
  const { result } = renderHook(() => useFileDrop(onFiles));
  act(() => { window.dispatchEvent(dragEvent("dragenter", [], ["text/plain"])); });
  expect(result.current).toBe(false);
  act(() => { window.dispatchEvent(dragEvent("drop", [], ["text/plain"])); });
  expect(onFiles).not.toHaveBeenCalled();
});

it("stays dragging until the last leave and accepts the drop by cancelling dragover", () => {
  const { result } = renderHook(() => useFileDrop(vi.fn()));
  act(() => { window.dispatchEvent(dragEvent("dragenter")); window.dispatchEvent(dragEvent("dragenter")); });
  act(() => { window.dispatchEvent(dragEvent("dragleave")); });
  expect(result.current).toBe(true);
  act(() => { window.dispatchEvent(dragEvent("dragleave")); });
  expect(result.current).toBe(false);
  const over = dragEvent("dragover");
  window.dispatchEvent(over);
  expect(over.defaultPrevented).toBe(true);
});

it("stops listening after unmount", () => {
  const onFiles = vi.fn();
  const { unmount } = renderHook(() => useFileDrop(onFiles));
  unmount();
  window.dispatchEvent(dragEvent("drop", [new File(["x"], "A.nam")]));
  expect(onFiles).not.toHaveBeenCalled();
});

it("imports nested NAM files from every directory reader batch", async () => {
  const onFiles = vi.fn();
  renderHook(() => useFileDrop(onFiles));
  const file = (name: string) => ({
    name, isFile: true, isDirectory: false,
    file: (done: (value: File) => void) => done(new File(["model"], name)),
  });
  const dir = (name: string, batches: unknown[][]) => ({
    name, isFile: false, isDirectory: true,
    createReader: () => ({ readEntries: (done: (entries: unknown[]) => void) => done(batches.shift() ?? []) }),
  });
  const folder = dir("Pack", [[dir("Clean", [[file("One.NAM")]])], [file("Two.nam"), file("ignore.wav")]]);
  const event = new Event("drop", { bubbles: true, cancelable: true }) as DragEvent;
  Object.defineProperty(event, "dataTransfer", { value: {
    types: ["Files"], files: [new File([], "Pack"), new File(["loose"], "Loose.nam")],
    items: [{ webkitGetAsEntry: () => folder }],
  } });
  await act(async () => { window.dispatchEvent(event); });
  expect(onFiles.mock.calls[0][0].map((file: File) => file.webkitRelativePath || file.name))
    .toEqual(["Loose.nam", "Pack/Clean/One.NAM", "Pack/Two.nam"]);
});
