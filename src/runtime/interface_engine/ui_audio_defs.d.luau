
declare audio: {
    play: (source: string?) -> (),
    pause: () -> (),
    seek: (seconds: number) -> (),
    position: () -> number,
    playing: () -> boolean,
    duration: (source: string?) -> number,
    sample_rate: (source: string?) -> number,
    channels: (source: string?) -> number,
}
