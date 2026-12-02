import { useEffect, useRef, useState } from "react";

const hasFiles = (event: DragEvent) => Array.from(event.dataTransfer?.types ?? []).includes("Files");

async function directoryModels(entry: FileSystemEntry, parent = ""): Promise<File[]> {
  if (entry.name.startsWith(".")) return [];
  const path = parent + entry.name;
  if (entry.isFile) {
    if (!/\.nam$/i.test(entry.name)) return [];
    const file = await new Promise<File>((resolve, reject) => (entry as FileSystemFileEntry).file(resolve, reject));
    Object.defineProperty(file, "webkitRelativePath", {value: path});
    return [file];
  }
  if (!entry.isDirectory) return [];
  const reader = (entry as FileSystemDirectoryEntry).createReader();
  const files: File[] = [];
  for (;;) {
    const entries = await new Promise<FileSystemEntry[]>((resolve, reject) => reader.readEntries(resolve, reject));
    if (entries.length === 0) return files;
    for (const child of entries) files.push(...await directoryModels(child, path + "/"));
  }
}

/** Files dropped anywhere in the window. Returns true while files are over the window. */
export function useFileDrop(onFiles: (files: File[]) => void): boolean {
  const [dragging, setDragging] = useState(false);
  const depth = useRef(0);
  const handler = useRef(onFiles);
  handler.current = onFiles;
  useEffect(() => {
    let active = true;
    const enter = (event: DragEvent) => { if (!hasFiles(event)) return; depth.current += 1; setDragging(true); };
    const leave = () => { depth.current = Math.max(0, depth.current - 1); if (depth.current === 0) setDragging(false); };
    const over = (event: DragEvent) => { if (hasFiles(event)) event.preventDefault(); };
    const drop = (event: DragEvent) => {
      if (!hasFiles(event)) return;
      event.preventDefault();
      depth.current = 0;
      setDragging(false);
      const transfer = event.dataTransfer;
      const entries = Array.from(transfer?.items ?? [], item => item.webkitGetAsEntry?.());
      const folders = entries.filter((entry): entry is FileSystemEntry => entry?.isDirectory === true);
      const folderNames = new Set(folders.map(entry => entry.name));
      const files = Array.from(transfer?.files ?? []).filter(file => !folderNames.has(file.name));
      if (folders.length === 0) {
        handler.current(files);
        return;
      }
      void Promise.allSettled(folders.map(folder => directoryModels(folder))).then(results => {
        if (active) handler.current([...files, ...results.flatMap(result => result.status === "fulfilled" ? result.value : [])]);
      });
    };
    window.addEventListener("dragenter", enter);
    window.addEventListener("dragleave", leave);
    window.addEventListener("dragover", over);
    window.addEventListener("drop", drop);
    return () => {
      active = false;
      window.removeEventListener("dragenter", enter);
      window.removeEventListener("dragleave", leave);
      window.removeEventListener("dragover", over);
      window.removeEventListener("drop", drop);
    };
  }, []);
  return dragging;
}
