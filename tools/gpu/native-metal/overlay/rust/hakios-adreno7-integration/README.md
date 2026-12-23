# hakios-adreno7-integration

Tests on a build host of the whole of it, with no GPU: upstream's `XnuAdrenoBackend` (`rust/backend-xnu-adreno`,
not a line changed) with the port's transport (`backend-hakios-adreno7`, cargo feature `hakios-adreno7` of upstream's
crate) over the model of the hakios kernel (`fake-kernel`): what upstream asks for is what the kernel is asked.

    cargo test -p hakios-adreno7-integration
    NM_V2_DISABLE_PM4_RING=1 cargo test -p hakios-adreno7-integration -- --ignored     # the IB pool without the ring arena
