import { useEffect, useRef, useState } from "react";

import type { ManagerTransport } from "../../api/transport";
import type { Preset } from "../../api/types";
import type { PreviewConnection } from "../../api/preview";

type Input = {
  client?: ManagerTransport;
  available: boolean;
  loadId?: number;
  bank: number;
  slot: number;
  revision?: string;
  present: Preset;
};

export function useLivePreview(input: Input) {
  const [active, setActive] = useState(false);
  const [status, setStatus] = useState("Live Preview");
  const [resumeVersion, setResumeVersion] = useState(0);
  const [message, setMessage] = useState<string>();
  const connection = useRef<PreviewConnection | undefined>(undefined);
  const latest = useRef(input);
  latest.current = input;
  const lastSent = useRef("");
  const inFlight = useRef<Promise<void> | undefined>(undefined);
  const paused = useRef(false);
  const scheduled = useRef<ReturnType<typeof setTimeout> | undefined>(undefined);
  const epoch = useRef(0);

  const stop = async () => {
    ++epoch.current;
    clearTimeout(scheduled.current);
    scheduled.current = undefined;
    const previous = connection.current;
    connection.current = undefined;
    setActive(false);
    setStatus("Live Preview");
    await previous?.stop();
  };

  const flush = async (preset: Preset) => {
    await inFlight.current;
    const current = connection.current;
    if (!current) return;
    const serialized = JSON.stringify(preset);
    if (serialized === lastSent.current) return;
    setStatus("Sending preview");
    const sending = current.update(preset);
    inFlight.current = sending;
    try {
      await sending;
      if (connection.current !== current) throw new Error("The preview session ended.");
      lastSent.current = serialized;
      setStatus("Previewing draft");
    } finally {
      inFlight.current = undefined;
      setResumeVersion((value) => value + 1);
    }
  };

  const start = async () => {
    const startEpoch = ++epoch.current;
    setMessage(undefined);
    setStatus("Starting preview");
    let opened: PreviewConnection | undefined;
    try {
      const current = latest.current;
      if (!current.client?.openPreview || !current.revision) throw new Error("Load this saved preset first.");
      opened = await current.client.openPreview();
      await opened.begin(current.bank, current.slot, current.revision);
      if (epoch.current !== startEpoch) { await opened.stop(); return; }
      connection.current = opened;
      opened.onEnded = (reason) => {
        if (connection.current !== opened) return;
        connection.current = undefined;
        ++epoch.current;
        setActive(false);
        setStatus("Live Preview");
        setMessage(reason);
      };
      lastSent.current = "";
      await flush(latest.current.present);
      setActive(true);
    } catch (reason) {
      await opened?.stop().catch(() => undefined);
      if (epoch.current !== startEpoch) return;
      connection.current = undefined;
      setActive(false);
      setStatus("Live Preview");
      setMessage(reason instanceof Error ? reason.message : "Could not start preview.");
    }
  };

  useEffect(() => {
    if (!active || paused.current || scheduled.current !== undefined) return;
    const updateEpoch = epoch.current;
    scheduled.current = setTimeout(() => {
      scheduled.current = undefined;
      if (paused.current || inFlight.current) return;
      void flush(latest.current.present).catch(async (reason: Error) => {
        if (epoch.current !== updateEpoch) return;
        setMessage(reason.message);
        await stop().catch(() => undefined);
      });
    }, 40);
  }, [input.present, active, resumeVersion]);

  useEffect(() => {
    if (!active) return;
    const finalUpdate = (event: Event) => {
      if (!(event.target instanceof Element) || !event.target.closest('[role="slider"]') || paused.current) return;
      clearTimeout(scheduled.current);
      scheduled.current = undefined;
      const updateEpoch = epoch.current;
      void (async () => {
        await inFlight.current;
        if (epoch.current !== updateEpoch || paused.current) return;
        await flush(latest.current.present);
      })().catch(async (reason: Error) => {
        if (epoch.current !== updateEpoch) return;
        setMessage(reason.message);
        await stop().catch(() => undefined);
      });
    };
    window.addEventListener("pointerup", finalUpdate);
    window.addEventListener("keyup", finalUpdate);
    return () => {
      window.removeEventListener("pointerup", finalUpdate);
      window.removeEventListener("keyup", finalUpdate);
    };
  }, [active]);

  useEffect(() => {
    setActive(false);
    setStatus("Live Preview");
    setMessage(undefined);
    return () => {
      clearTimeout(scheduled.current);
      scheduled.current = undefined;
      ++epoch.current;
      const previous = connection.current;
      connection.current = undefined;
      void previous?.stop().catch(() => undefined);
    };
  }, [input.client, input.loadId]);

  return {
    active, status, message, available: input.available && Boolean(input.client?.openPreview),
    async toggle() {
      try { await (active ? stop() : start()); }
      catch (reason) { setMessage(reason instanceof Error ? reason.message : "Could not stop preview."); }
    },
    stop,
    async prepareSave(preset: Preset) {
      paused.current = true;
      await flush(preset);
    },
    async saved(revision?: string) {
      try {
        if (connection.current && revision) await connection.current.checkpoint(revision);
      } finally {
        paused.current = false;
        setResumeVersion((value) => value + 1);
      }
    },
    resume() { paused.current = false; setResumeVersion((value) => value + 1); },
  };
}

export type LivePreviewState = ReturnType<typeof useLivePreview>;
