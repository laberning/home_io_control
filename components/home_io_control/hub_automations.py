## @file
## @brief The hub's management actions and events as ESPHome automations: code generation.
## @ingroup hioc_codegen
##
## Registers one automation action per row of ``MANAGEMENT_ACTIONS`` (``home_io_control.<action>``, arguments as
## templatable strings, the Home Assistant action's argument names) and builds the hub's two triggers from
## ``HUB_EVENTS`` (``on_action_result:``, ``on_sender_event:``). The C++ side is automation.h; the two tables are
## mirrors of the C++ ones and are checked by ``tests/sync/management_actions_sync_test.cpp`` (ADR 0138). Importing
## this module registers the actions with ESPHome, so ``__init__.py`` imports it. A leaf module: it never imports
## ``__init__.py``.

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.const import CONF_ID, CONF_TRIGGER_ID

from .hub_names import IOHomeControlComponent, home_io_control_ns
from .hub_validators import BOOLEAN_EVENT_VARIABLES, HUB_EVENTS, MANAGEMENT_ACTIONS

ManagementAction = home_io_control_ns.class_("ManagementAction", automation.Action)
# The map of all fields of an event, as the Home Assistant event carries them (hub_events.h).
HubEventFields = home_io_control_ns.class_("HubEventFields")


def _argument_string(value):
    """An action argument: any scalar, passed as text. A YAML boolean becomes "true" or "false" rather than
    ESPHome's request to quote it, because the one boolean argument (`allow_lower`) reads either form."""
    if isinstance(value, bool):
        return "true" if value else "false"
    return cv.string(value)


def action_schema(argument_names):
    """The schema of one automation action: the hub's `id` and every argument of the Home Assistant action, each a
    required templatable string, so a misspelled, missing or additional argument is a validation error."""
    return cv.Schema(
        {
            cv.GenerateID(): cv.use_id(IOHomeControlComponent),
            **{cv.Required(name): cv.templatable(_argument_string) for name in argument_names},
        }
    )


def _action_to_code(name, argument_names):
    """The code generator of the action `name`: a ManagementAction that holds the name and the argument values."""

    async def to_code(config, action_id, template_arg, args):
        hub = await cg.get_variable(config[CONF_ID])
        var = cg.new_Pvariable(action_id, template_arg, hub, name)
        for argument in argument_names:
            value = await cg.templatable(config[argument], args, cg.std_string)
            cg.add(var.add_argument(value))
        return var

    return to_code


for _name, (_arguments, _probe_only) in MANAGEMENT_ACTIONS.items():
    # Synchronous: the action never defers its continuation, so the arguments are only read during the call.
    automation.register_action(
        f"home_io_control.{_name}", ManagementAction, action_schema(_arguments), synchronous=True
    )(_action_to_code(_name, _arguments))


def _trigger_class(kind, variables):
    """The C++ trigger class of an event kind ("SENDER_EVENT" is SenderEventTrigger) and the variables it hands over:
    `data` first, then each named field as a string, or a boolean for BOOLEAN_EVENT_VARIABLES."""
    parameters = [(HubEventFields, "data")] + [
        (cg.bool_ if name in BOOLEAN_EVENT_VARIABLES else cg.std_string, name) for name in variables
    ]
    class_name = kind.title().replace("_", "") + "Trigger"
    trigger_class = home_io_control_ns.class_(
        class_name, automation.Trigger.template(*(parameter for parameter, _ in parameters))
    )
    return trigger_class, parameters


_TRIGGERS = {key: _trigger_class(kind, variables) for key, (kind, variables) in HUB_EVENTS.items()}


def trigger_schema_entries():
    """The trigger keys to add to the hub's schema: one optional automation per row of HUB_EVENTS."""
    return {
        cv.Optional(key): automation.validate_automation(
            {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(trigger_class)}
        )
        for key, (trigger_class, _) in _TRIGGERS.items()
    }


async def triggers_to_code(config, hub):
    """Build the automations of the triggers the hub's configuration uses; a configuration with none generates nothing."""
    for key, (trigger_class, parameters) in _TRIGGERS.items():
        for conf in config.get(key, []):
            trigger = cg.new_Pvariable(conf[CONF_TRIGGER_ID], hub)
            await automation.build_automation(trigger, parameters, conf)
