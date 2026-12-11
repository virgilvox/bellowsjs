import type { DocPage } from '../types';

const page: DocPage = {
  slug: 'inputs-and-outputs',
  title: 'Inputs and outputs',
  blurb: 'Route channels out of the master to your own Web Audio graph, and play any source through bellows effects.',
  prev: 'midi',
  next: 'custom-dsp',
  body: `
By the end of this page you can take one instrument out of the mix on its own, and put a microphone or any other Web Audio source through bellows effects.

By default everything bellows plays meets in one master and leaves through \`b.analyser\` to the speakers. Direct outputs and inputs, new in 0.5.2, are extra connections on the kernel's node that you ask for at boot. A page that asks for neither builds the same node and renders the same samples as before.

## Direct outputs

\`\`\`js
const b = await Bellows.boot({ outputs: 2 });

const kick = b.voice('kick');                        // stays in the master
const bass = b.voice('va', { cutoff: 600 }).route(1); // plays out of output 1 instead
const keys = b.voice('fm').route(2);

// a direct output is connected to nothing until you connect it
b.outputNode(1).connect(b.ctx.destination);
b.outputNode(2).connect(b.ctx.destination);

// record the bass on its own while the piece plays
const stem = b.ctx.createMediaStreamDestination();
b.outputNode(1).connect(stem);
new MediaRecorder(stem.stream).start();
\`\`\`

\`Bellows.boot({ outputs: n })\` asks for 0 to 16 stereo outputs beside the master. \`inst.route(k)\` sends a channel to output k, after its inserts, gain and pan, and \`route(0)\` brings it back to the master. \`b.outputNode(k)\` is output k as an AudioNode, the same node on every call, numbered from 1, and \`b.outputs\` says how many there are. A number outside 1 to \`b.outputs\` throws a RangeError naming the boot option.

A routed channel leaves the master, so it skips everything that happens there: the master chain (\`b.masterFx\`), the master meter (\`b.analyser\`) and the speakers, unless you connect its output to them yourself. Its sends still reach their buses, and the bus returns stay in the master, so a routed synth keeps its share of a shared reverb.

## Direct inputs

\`\`\`js
const b = await Bellows.boot({ inputs: 1 });

const mic = await navigator.mediaDevices.getUserMedia({
  audio: { echoCancellation: false, noiseSuppression: false, autoGainControl: false },
});
b.ctx.createMediaStreamSource(mic).connect(b.inputNode(1));

const voice = b.inputChannel(1)
  .fx(['filter', { type: 9, cutoff: 900, resonance: 0.6 }], 'plate')
  .gain(0.8);
\`\`\`

\`Bellows.boot({ inputs: n })\` asks for 0 to 16 inputs. \`b.inputNode(k)\` is input k as a node to connect a source into, and \`b.inputChannel(k)\` makes a channel whose sound is that input instead of an engine. Everything a channel has works on it: \`fx\`, \`fxParam\`, \`gain\`, \`pan\`, \`send\`, \`route\` and \`dispose\`. Notes and engine parameters do nothing, since there is no engine. A mono source plays in both sides.

The browser's call processing is made for speech and works against music: echo cancellation, noise suppression and automatic gain all change what you play, which is why the example turns them off. With them off, a microphone that can hear the speakers feeds back, so listen on headphones.

The two halves combine. An input channel can be routed to a direct output, which gives you a processed signal to record or send onward without it ever reaching the master.

## Offline renders

\`b.render()\` replays the piece through a fresh kernel with no host around it, so it has no direct inputs or outputs: routed channels render in the master, and input channels are silent because nothing feeds them. The same holds for \`renderOffline\` in Node.

## Under a plugin kernel

The WebAssembly kernel bellowsjs plays by default routes them as the TypeScript one does. A plugin can bring its own kernel ([WebAssembly](/docs/webassembly) has one). Such a kernel routes direct inputs and outputs only if its plugin declares \`directIO\`, as bellows-wasm does. Under any other plugin kernel \`b.outputs\` and \`b.inputs\` read 0, \`route()\`, \`outputNode()\` and \`inputChannel()\` throw, and every channel stays in the master.

Notes come in over [MIDI](/docs/midi) and sound comes in and goes out here. To go further and extend the engine itself, write your own units: [Custom DSP](/docs/custom-dsp).
`,
};

export default page;
