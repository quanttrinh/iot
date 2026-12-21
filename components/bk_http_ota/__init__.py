import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import automation
from esphome.const import CONF_ID, CONF_URL

AUTO_LOAD = ["ota", "md5"]

CONF_MD5 = "md5"
CONF_HTTP_TIMEOUT = "http_timeout"
CONF_STALL_TIMEOUT = "stall_timeout"

ns = cg.esphome_ns.namespace("bk_http_ota")
BkHttpOta = ns.class_("BkHttpOta", cg.Component)
FlashAction = ns.class_("FlashAction", automation.Action)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(BkHttpOta),
            cv.Optional(CONF_HTTP_TIMEOUT): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_STALL_TIMEOUT): cv.positive_time_period_milliseconds,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["bk72xx"]),
)


@automation.register_action(
    "bk_http_ota.flash",
    FlashAction,
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(BkHttpOta),
            cv.Required(CONF_URL): cv.templatable(cv.string),
            cv.Required(CONF_MD5): cv.templatable(cv.string),
        }
    ),
    synchronous=False,
)
async def flash_to_code(config, action_id, template_arg, args):
    parent = await cg.get_variable(config[CONF_ID])
    var = cg.new_Pvariable(action_id, template_arg, parent)
    cg.add(var.set_url(await cg.templatable(config[CONF_URL], args, cg.std_string)))
    cg.add(var.set_md5(await cg.templatable(config[CONF_MD5], args, cg.std_string)))
    return var


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    if CONF_HTTP_TIMEOUT in config:
        cg.add(var.set_http_timeout(config[CONF_HTTP_TIMEOUT]))
    if CONF_STALL_TIMEOUT in config:
        cg.add(var.set_stall_timeout(config[CONF_STALL_TIMEOUT]))
