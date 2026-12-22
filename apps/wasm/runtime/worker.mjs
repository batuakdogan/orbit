import { createRuntime } from "./runtime.mjs";

const receive = createRuntime(message => self.postMessage(message));
self.onmessage = event => receive(event.data);
self.onmessageerror = () => { throw new Error("Could not decode worker request"); };
