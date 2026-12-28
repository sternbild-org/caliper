"""Check the dictionary of a watched model with the offline interpretability fixture."""

from unittest.mock import patch


def test_setup_reports_the_dictionary_of_the_watched_model(capsys):
    from caliper.interp import load_backend

    offline = load_backend("tiny-lm")
    with patch("caliper.interp.load_backend", return_value=offline):
        # --8<-- [start:setup]
        import caliper
        from caliper.interp import load_backend

        backend = load_backend(
            "gpt2-small",
            "gpt2-small-res-jb",
            sae_id="blocks.8.hook_resid_pre",
        )
        watch = caliper.watch(backend.model, activations=False, groups=False)
        print(backend.dictionary.metadata)
        # --8<-- [end:setup]
    try:
        metadata = backend.dictionary.metadata
        assert metadata["layers"] == backend.model.cfg.n_layers
        assert capsys.readouterr().out.strip() == str(metadata)
    finally:
        watch.remove()
