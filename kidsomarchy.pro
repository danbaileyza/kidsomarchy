TEMPLATE = subdirs
SUBDIRS = core kidsd kidsctl kidstv workshop tests
kidsd.depends = core
kidsctl.depends = core
tests.depends = core
