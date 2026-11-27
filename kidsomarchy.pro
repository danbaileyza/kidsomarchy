TEMPLATE = subdirs
SUBDIRS = core kidsd kidsctl kidstv tests
kidsd.depends = core
kidsctl.depends = core
tests.depends = core
