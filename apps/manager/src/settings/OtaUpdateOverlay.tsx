import * as Dialog from "@radix-ui/react-dialog";
import { useEffect, useRef, useState } from "react";

import type { UpdateStatus } from "../api/types";
import "../app/dialogs.css";
import { useDeviceSession } from "../connection/deviceSession";
import { paletteVariables, type PaletteId } from "../theme/accent";
import "./otaOverlay.css";

export const updatePhases: Partial<Record<string, string>> = {
  downloading: "Downloading the release…",
  verifying: "Verifying the signed release…",
  staged: "Preparing to restart…",
  restarting: "Restarting the pedal applications…",
  validating: "Checking that the new software is running…",
};

export function OtaUpdateOverlay({
  palette,
  suppressed,
}: {
  palette: PaletteId;
  suppressed: boolean;
}) {
  const session = useDeviceSession();
  const [phase, setPhase] = useState<string>();
  const dialogContent = useRef<HTMLDivElement>(null);
  const active = phase !== undefined;

  const updateAvailable = session.status === "connected"
    && Boolean(session.client?.getUpdateStatus)
    && session.device?.capabilities.softwareUpdate === true;

  useEffect(() => {
    if (active) dialogContent.current?.focus();
  }, [active]);

  useEffect(() => {
    if (!updateAvailable || !session.client?.getUpdateStatus || suppressed) {
      if (!suppressed) setPhase(undefined);
      return;
    }
    const client = session.client;
    let cancelled = false;
    let inFlight = false;
    let tracking = false;

    const poll = async () => {
      if (inFlight || cancelled) return;
      inFlight = true;
      try {
        const status: UpdateStatus = await client.getUpdateStatus();
        if (cancelled) return;
        const nextPhase = updatePhases[status.state];
        if (nextPhase) {
          tracking = true;
          setPhase(nextPhase);
        } else if (tracking) {
          if (status.state === "succeeded") {
            setPhase("Update complete. Reopening Manager…");
            window.location.reload();
            return;
          }
          tracking = false;
          setPhase(undefined);
        }
      } catch {
        if (!cancelled && tracking) {
          setPhase("Waiting for the pedal to reconnect…");
        }
      } finally {
        inFlight = false;
      }
    };

    void poll();
    const timer = window.setInterval(() => void poll(), 2_000);
    return () => {
      cancelled = true;
      window.clearInterval(timer);
    };
  }, [session.client, suppressed, updateAvailable]);

  if (!active || suppressed) return null;

  return (
    <Dialog.Root open onOpenChange={() => {}}>
      <Dialog.Portal>
        <div className="portal-surface" data-palette={palette} style={paletteVariables(palette)}>
          <Dialog.Overlay className="dlg-scrim" />
          <Dialog.Content
            ref={dialogContent}
            className="ota-overlay"
            onEscapeKeyDown={(event) => event.preventDefault()}
            onPointerDownOutside={(event) => event.preventDefault()}
            onInteractOutside={(event) => event.preventDefault()}
            onKeyDown={(event) => event.stopPropagation()}
          >
            <div className="ota-overlay__content">
              <Dialog.Title className="ota-overlay__title">Updating Ardor</Dialog.Title>
              <div className="ota-overlay__activity" aria-hidden="true"><span /></div>
              <p className="ota-overlay__phase" role="status">{phase}</p>
              <Dialog.Description className="ota-overlay__description">
                Keep the pedal powered. Manager will reopen when the update finishes.
              </Dialog.Description>
            </div>
          </Dialog.Content>
        </div>
      </Dialog.Portal>
    </Dialog.Root>
  );
}
