import { Send } from "lucide-react";

import { Button } from "../components/ui";
import { useDeviceSession } from "../connection/deviceSession";
import { usePresetEditorContext } from "../presets/editor/EditorContext";
import { Tag } from "../ui/Tag";

/** Preview acknowledgements distinguish an audible draft from a saved live preset. */
export function LiveState() {
  const editor = usePresetEditorContext();
  const session = useDeviceSession();
  if (session.busy.apply || editor.saving) return <Tag tone="line">Sending to the pedal</Tag>;
  if (editor.preview.active) return <Tag tone="live">{editor.preview.status}</Tag>;
  if (editor.dirty) {
    return (
      <Button variant="secondary" disabled={!editor.validation.canApply} onClick={() => void editor.saveAndApply()}
        title="Saves the slot, then loads it on the pedal"><Send size={15} /><span className="lbl">Save and load</span></Button>
    );
  }
  if (editor.runtimeMatchesDraft) return <span className="hide-sm"><Tag tone="live" title="The pedal plays this saved preset">LIVE ON PEDAL</Tag></span>;
  return <Button variant="secondary" disabled={!editor.validation.canApply} onClick={() => void editor.apply()}><Send size={15} /><span className="lbl">Load on pedal</span></Button>;
}
