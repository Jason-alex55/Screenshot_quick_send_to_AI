# Nothing is built from this directory right now.
#
# The previous self-test covered CaptureAiCoordinator, which belonged to the
# API transport that has been removed (see src/ai/docs/INDEX.md for why).
#
# Testing RopeStore would be the most valuable remaining target, but it first
# needs its storage directory injected instead of read through ConfigHandler:
# confighandler.h includes widgets/capture/capturetoolbutton.h, so linking it
# would drag most of the GUI layer into a "unit" test.
#
# The CLI option tests (action_options.sh, path_option.sh) still run by hand.
