# Product Direction

Caliper is a live instrument bench for machine learning models. An ML engineer and an AI agent build interactive instruments on a running model, during training or inference. The instruments show what the model does and why, and they change it. This page states the north star of Caliper and the user walk. The [Plan Rules](plan.md#plan-rules) give the source of each plan entry and the owner of this page.

## Users

Caliper is for ML engineers and researchers who work in PyTorch on their own Mac or NVIDIA machine. They debug training, interpret what a model has learned, explore data and embeddings, and show a model to other people.

## Workflow

The engineer connects a model with one line in Caliper Py (`caliper.watch(model)`) or opens the model directly in Caliper App. Caliper then reads the model's tensors on the GPU while it runs, without a copy and without slowing the training.

The engineer asks a plain-language question in Caliper App or an external agent. Examples include "why does the loss spike?" and "what does this attention head look at?". The agent builds an instrument for that question in seconds. An instrument holds plots, 3-D views, visuals that the GPU computes from the model's tensors, and controls. The engineer can also build or change an instrument by hand.

The engineer then works with the instrument. A click, a selection, a step through training, a new input, a pause or a changed parameter goes back to the model, and the model responds while it runs. Thus the engineer tests an idea instead of only looking at a chart. Finally, the engineer saves the instrument and uses it again on the next run or the next model, or shares it.

## Distinction

An instrument is live, so it shows the model while it runs, not a log after the run. It reads tensors on the GPU, so training keeps its speed. It works in two directions, so the engineer steers the model as well as watches it. An agent builds it on demand, so nobody writes an instrument by hand. It runs in Caliper App and Caliper Web.

Caliper is not an experiment tracker, a plotting library, a game engine or a training framework.

## Example Sessions

<!-- by hand: The author selects an example session for each goal. -->
| Goal | Session |
|---|---|
| Debug training | An attention-entropy view over the training steps shows heads that collapse before a loss spike. The engineer lowers the learning rate and watches the run recover. |
| Interpret a model | One attention head shows its pattern on a sentence and the tokens it promotes. A control turns the head off, and the output changes. |
| Explore data and outputs | An embedding map of the dataset shows each class in its own color, and a click on a point opens its example. |

## User Walk

The user walk is the path of a person through Caliper, from the first open of a model to a session on a hosted machine. Each step is one capability. The steps are in the order of use, and the [Plan](plan.md) takes them to a feature set that works:

1. **Open a running model.** A person installs Caliper and opens a running PyTorch model in Caliper App. The built-in MNIST demo or a script with one line of Caliper Py is enough.
2. **Watch it.** Live instruments show the model while it trains. Each view updates in place and never shows a partial draw.
3. **Ask the agent for an instrument and approve it.** The person asks the agent a question about the running model, and the agent builds an instrument for it. The person approves the card of the agent, and the instrument shows live data.
4. **Control the run from any window.** The person pauses, steps and changes parameters from Caliper App or from a Caliper Web window. Each window shows the same session, and a window can look at another part of it.
5. **Keep and reuse the instrument.** The person saves the instrument and opens it again on a new run.
6. **Do the same on a remote GPU.** The person takes the same walk while the model trains on a remote GPU machine, such as a DGX Spark.
7. **Show it to an audience.** The person gives a link to an audience outside the local network. Each member watches the live instruments in a browser, and only the person changes the session.
8. **Record and replay a run.** The person records a run of a demo. Each person who opens the recording moves through its steps and sees the stored results, with no model at work.
9. **Start a session on a hosted machine.** A person signs in from a browser, with no install, and starts a built-in demo or a recorded run on a hosted machine.
