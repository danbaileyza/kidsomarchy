TEMPLATE = subdirs
SUBDIRS = core kidsd kidsctl kidstv kidshome workshop tests
kidsd.depends = core
kidsctl.depends = core
kidshome.depends = core
tests.depends = core
