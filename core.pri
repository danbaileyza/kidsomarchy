# Link against the static core library from a sibling directory.
INCLUDEPATH += $$PWD/core
LIBS += -L$$shadowed($$PWD)/core -lkidscore
PRE_TARGETDEPS += $$shadowed($$PWD)/core/libkidscore.a
