"""Check the public series call against both senders and a viewer without the step capability."""

from net_cases import Client, run
from net_cases import mode as mode
from net_cases import server as server

import caliper
from caliper import _wire as w


class StepReader(Client):
    async def send(self, message):
        if isinstance(message, w.Hello):
            message.capabilities = [w.CAP_SERIES_STEPS]
        await super().send(message)


def test_late_readers_choose_the_revised_line_or_the_original_appends(server):
    async def exercise():
        name = "sparse_metric"
        caliper.series(1, name, step=2)
        async with StepReader(server) as reader:
            await reader.subscribe(1, name)
            for value, step in enumerate((2, 17, 9, 17, 9, 9), start=1):
                if value > 1:
                    caliper.series(value, name, step=step)
                message = await reader.expect(w.Series)
                assert message.replace_from == step
                assert message.steps.array().tolist() == [step]
                assert message.values.array().tolist() == [value]
            async with StepReader(server) as late, Client(server) as old:
                await late.subscribe(2, name)
                message = await late.expect(w.Series)
                assert message.steps.array().tolist() == [2, 9]
                assert message.values.array().tolist() == [1, 6]
                await old.subscribe(3, name)
                message = await old.expect(w.Series)
                assert message.steps is None and message.replace_from is None
                assert message.values.array().tolist() == [1, 2, 3, 4, 5, 6]

    run(exercise())
