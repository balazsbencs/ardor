import { newRequestId } from "./requestId";
import type { Preset } from "./types";

export type PreviewReply = {
  type: string;
  requestId: string;
  activationId?: string;
  sessionId?: string;
  sequence?: number;
  revision?: string;
  message?: string;
  blocked?: string;
  bank?: number;
  slot?: number;
};

export class PreviewConnection {
  private socket: WebSocket;
  private pending?: { id: string; resolve(reply: PreviewReply): void; reject(reason: Error): void };
  private queue: Promise<unknown> = Promise.resolve();
  private timer?: ReturnType<typeof setTimeout>;
  private heartbeat?: ReturnType<typeof setInterval>;
  private sessionId?: string;
  private activationId?: string;
  private sequence = 0;
  private closed = false;
  onEnded?: (message: string) => void;

  private constructor(url: string) {
    this.socket = new WebSocket(url);
    this.socket.onmessage = ({ data }) => {
      try {
        const reply = JSON.parse(String(data)) as PreviewReply;
        if (reply.type === "ended") {
          this.fail(new Error(reply.message ?? "Live preview ended."));
          return;
        }
        if (!this.pending || reply.requestId !== this.pending.id) throw new Error("Unexpected preview response.");
        clearTimeout(this.timer);
        const pending = this.pending;
        this.pending = undefined;
        if (reply.type === "error") pending.reject(new Error(reply.message ?? "Preview was rejected."));
        else pending.resolve(reply);
      } catch (reason) {
        this.fail(reason instanceof Error ? reason : new Error("Invalid preview response."));
      }
    };
    this.socket.onclose = () => this.fail(new Error("Live preview disconnected. Your draft is preserved."));
    this.socket.onerror = () => this.fail(new Error("Could not connect live preview."));
  }

  static async connect(baseUrl: string, token?: string): Promise<PreviewConnection> {
    const url = new URL(baseUrl + "/api/runtime/preview", window.location.href);
    url.protocol = url.protocol === "https:" ? "wss:" : "ws:";
    const connection = new PreviewConnection(url.href);
    await new Promise<void>((resolve, reject) => {
      const timeout = setTimeout(() => {
        connection.fail(new Error("Live preview connection timed out."));
        reject(new Error("Live preview connection timed out."));
      }, 3000);
      connection.socket.addEventListener("open", () => {
        clearTimeout(timeout);
        connection.socket.send(JSON.stringify({ type: "authenticate", token }));
        resolve();
      }, { once: true });
      connection.socket.addEventListener("close", () => {
        clearTimeout(timeout);
        reject(new Error("Could not connect live preview."));
      }, { once: true });
    });
    return connection;
  }

  private fail(reason: Error) {
    if (this.closed) return;
    this.closed = true;
    clearTimeout(this.timer);
    clearInterval(this.heartbeat);
    this.pending?.reject(reason);
    this.pending = undefined;
    this.socket.close();
    this.onEnded?.(reason.message);
  }

  private request(type: string, fields: Record<string, unknown> = {}): Promise<PreviewReply> {
    const execute = () => new Promise<PreviewReply>((resolve, reject) => {
      if (this.closed || this.socket.readyState !== WebSocket.OPEN) {
        reject(new Error("Live preview is disconnected."));
        return;
      }
      const id = newRequestId();
      this.pending = { id, resolve, reject };
      this.timer = setTimeout(() => this.fail(new Error("The pedal did not acknowledge live preview.")), 3000);
      this.socket.send(JSON.stringify({
        type, requestId: id, activationId: this.activationId, sessionId: this.sessionId, ...fields,
      }));
    });
    const result = this.queue.then(execute);
    this.queue = result.catch(() => undefined);
    return result;
  }

  async begin(bank: number, slot: number, revision: string) {
    const ready = await this.request("hello");
    if (ready.blocked) throw new Error(ready.blocked);
    this.activationId = ready.activationId;
    const started = await this.request("begin", { bank, slot, revision });
    this.sessionId = started.sessionId;
    this.heartbeat = setInterval(() => {
      void this.request("heartbeat").catch((reason: Error) => this.fail(reason));
    }, 1000);
  }

  async update(preset: Preset) {
    const sequence = ++this.sequence;
    const reply = await this.request("update", { sequence, preset });
    if (reply.sequence !== sequence) throw new Error("The pedal acknowledged a different preview update.");
  }

  async checkpoint(revision: string) {
    await this.request("checkpoint", { sequence: this.sequence, revision });
  }

  async stop() {
    clearInterval(this.heartbeat);
    try {
      if (this.sessionId && !this.closed) await this.request("stop");
    } finally {
      this.onEnded = undefined;
      this.fail(new Error("Live preview stopped."));
    }
  }
}
