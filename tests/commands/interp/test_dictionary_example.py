"""Check the dictionary of a watched model with the offline interpretability fixture."""

# --8<-- [start:setup]
import caliper
from caliper.interp import load_backend


def watch_dictionary(model_ref, dictionary_ref=None, *, sae_id=None):
    backend = load_backend(model_ref, dictionary_ref, sae_id=sae_id)
    watch = caliper.watch(backend.model, activations=False, groups=False)
    print(backend.dictionary.metadata)
    return backend, watch


if __name__ == "__main__":
    backend, watch = watch_dictionary(
        "gpt2-small",
        "gpt2-small-res-jb",
        sae_id="blocks.8.hook_resid_pre",
    )
# --8<-- [end:setup]


def test_setup_reports_the_dictionary_of_the_watched_model(capsys):
    backend, watch = watch_dictionary("tiny-lm")
    try:
        metadata = backend.dictionary.metadata
        assert metadata["layers"] == backend.model.cfg.n_layers
        assert capsys.readouterr().out.strip() == str(metadata)
    finally:
        watch.remove()
