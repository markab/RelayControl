/*
 * The controller over Matter, for Alexa, Google Home and SmartThings.
 *
 *   endpoint 0      root node (name from settings, configuration version bumped when the
 *                   endpoints change)
 *   door            Window Covering, lift + position aware: 0 % (100ths) is open,
 *                   10000 is closed. UpOrOpen / DownOrClose / GoToLiftPercentage press
 *                   the door's buttons through control in door_command, before the
 *                   cluster's own handler, so a refusal reaches Alexa as a failure.
 *   outputs         On/Off Plug-in Unit (momentary, switch) or On/Off Light (light).
 *
 * Commissioning uses identity.h's passcode, discriminator and salt (a custom
 * CommissionableDataProvider), never the SDK's test values. The device attestation
 * certificate is still Espressif's test DAC (vendor 0xFFF1): an uncertified device.
 *
 * Door and relay changes from elsewhere (web page, HomeKit, sensors) arrive through a
 * control listener and are written to the attributes on the Matter thread.
 */
#include "matter_bridge.h"

#include <atomic>
#include <cinttypes>
#include <string>

#include <app-common/zap-generated/attributes/Accessors.h>
#include <app-common/zap-generated/cluster-objects.h>
#include <app/CommandHandler.h>
#include <app/clusters/closure-control-server/ClosureControlClusterDelegate.h>
#include <app/clusters/window-covering-server/window-covering-server.h>
#include <app/server/Server.h>
#include <crypto/CHIPCryptoPAL.h>
#include <esp_matter.h>
#include <clusters/closure_control/integration.h>
#include <esp_matter_providers.h>
#include <platform/CommissionableDataProvider.h>
#include <platform/ConnectivityManager.h>
#include <platform/DeviceInstanceInfoProvider.h>
#include <platform/PlatformManager.h>
#include <setup_payload/ManualSetupPayloadGenerator.h>
#include <setup_payload/QRCodeSetupPayloadGenerator.h>

#include "control.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "identity.h"
#include "indicators.h"
#include "net.h"
#include "nvs.h"
#include "settings.h"

using namespace esp_matter;
using namespace chip::app::Clusters;
using chip::app::Clusters::WindowCovering::NPercent100ths;
namespace CC = chip::app::Clusters::ClosureControl;
using IMStatus = chip::Protocols::InteractionModel::Status;
using chip::app::DataModel::MakeNullable;

static const char *TAG = "matter";

static constexpr uint16_t kNoEndpoint = 0xFFFF;
static constexpr uint16_t kOpen = 0, kClosed = 10000;
static constexpr uint32_t kSpake2pIterations = 1000;

static bool s_running;
static uint16_t s_door_ep = kNoEndpoint;    /* the door as a Window Covering */
static uint16_t s_closure_ep = kNoEndpoint; /* or as a Matter 1.5 Closure */
static uint16_t s_ch_ep[RC_CHANNELS];
static int8_t s_last_on[RC_CHANNELS];
static std::atomic<bool> s_allow_open{true};
static std::atomic<bool> s_sync_pending{false};
/* False until the first sync after start-up: writes before that are Matter restoring
 * values (StartUpOnOff, saved attributes), never a command, and must not move a relay. */
static bool s_ready;
/* True once a Matter app has paired, at start-up or since. Matter then releases
 * Bluetooth, so after the last pairing is removed only a restart brings it back. */
static bool s_was_paired;
static char s_manual[24], s_qr[40];

/* ---------- commissioning data from identity.h ---------- */

class IdentityCommissionableData : public chip::DeviceLayer::CommissionableDataProvider {
public:
    CHIP_ERROR GetSetupDiscriminator(uint16_t &d) override
    {
        d = identity_get()->matter_discriminator;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR SetSetupDiscriminator(uint16_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }
    CHIP_ERROR GetSpake2pIterationCount(uint32_t &n) override
    {
        n = kSpake2pIterations;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetSpake2pSalt(chip::MutableByteSpan &salt) override
    {
        const rc_identity_t *id = identity_get();
        return chip::CopySpanToMutableSpan(chip::ByteSpan(id->matter_salt, sizeof(id->matter_salt)), salt);
    }
    CHIP_ERROR GetSpake2pVerifier(chip::MutableByteSpan &buf, size_t &len) override
    {
        if (!mHaveVerifier) {
            const rc_identity_t *id = identity_get();
            chip::Crypto::Spake2pVerifier v;
            ReturnErrorOnFailure(v.Generate(kSpake2pIterations, chip::ByteSpan(id->matter_salt, sizeof(id->matter_salt)),
                                            id->matter_passcode));
            chip::MutableByteSpan out(mVerifier);
            ReturnErrorOnFailure(v.Serialize(out));
            mHaveVerifier = true;
        }
        len = sizeof(mVerifier);
        return chip::CopySpanToMutableSpan(chip::ByteSpan(mVerifier), buf);
    }
    CHIP_ERROR GetSetupPasscode(uint32_t &p) override
    {
        p = identity_get()->matter_passcode;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR SetSetupPasscode(uint32_t) override { return CHIP_ERROR_NOT_IMPLEMENTED; }

private:
    chip::Crypto::Spake2pVerifierSerialized mVerifier;
    bool mHaveVerifier = false;
};

static IdentityCommissionableData s_commissionable;

/* ---------- what the apps show about the device ---------- */

/* Basic Information: the SDK's defaults are TEST_VENDOR, TEST_PRODUCT and TEST_SN.
 * Report what HomeKit reports instead: maker, board, and the Wi-Fi MAC as the serial. */
class DeviceInfo : public chip::DeviceLayer::DeviceInstanceInfoProvider {
public:
    CHIP_ERROR GetVendorName(char *buf, size_t size) override { return copy("RelayControl", buf, size); }
    CHIP_ERROR GetVendorId(uint16_t &id) override
    {
        id = CONFIG_DEVICE_VENDOR_ID;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetProductName(char *buf, size_t size) override { return copy("ESP32-S3-Relay-6CH", buf, size); }
    CHIP_ERROR GetProductId(uint16_t &id) override
    {
        id = CONFIG_DEVICE_PRODUCT_ID;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetPartNumber(char *, size_t) override { return CHIP_DEVICE_ERROR_CONFIG_NOT_FOUND; }
    CHIP_ERROR GetProductURL(char *buf, size_t size) override
    {
        return copy("https://github.com/markab/RelayControl", buf, size);
    }
    CHIP_ERROR GetProductLabel(char *buf, size_t size) override { return copy("Garage door controller", buf, size); }
    CHIP_ERROR GetSerialNumber(char *buf, size_t size) override { return copy(identity_get()->mac_str, buf, size); }
    CHIP_ERROR GetManufacturingDate(uint16_t &, uint8_t &, uint8_t &) override
    {
        return CHIP_DEVICE_ERROR_CONFIG_NOT_FOUND;
    }
    CHIP_ERROR GetHardwareVersion(uint16_t &v) override
    {
        v = CONFIG_DEFAULT_DEVICE_HARDWARE_VERSION;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetHardwareVersionString(char *buf, size_t size) override { return copy("ESP32-S3", buf, size); }
    CHIP_ERROR GetRotatingDeviceIdUniqueId(chip::MutableByteSpan &) override { return CHIP_ERROR_NOT_IMPLEMENTED; }

private:
    static CHIP_ERROR copy(const char *v, char *buf, size_t size)
    {
        return strlcpy(buf, v, size) < size ? CHIP_NO_ERROR : CHIP_ERROR_BUFFER_TOO_SMALL;
    }
};

static DeviceInfo s_device_info;

/* ---------- state to attributes (Matter thread) ---------- */

static CC::GenericOverallCurrentState closure_current(const control_status_t &c)
{
    CC::CurrentPositionEnum p = c.door_state == DOOR_OPEN     ? CC::CurrentPositionEnum::kFullyOpened
                              : c.door_state == DOOR_CLOSED ? CC::CurrentPositionEnum::kFullyClosed
                                                            : CC::CurrentPositionEnum::kPartiallyOpened;
    /* SecureState stays null: without sensors, "closed" is only an estimate. */
    return CC::GenericOverallCurrentState(chip::MakeOptional(MakeNullable(p)));
}

static void sync_closure(const control_status_t &c)
{
    CC::ClosureControlCluster *cl = CC::GetClusterInstance(s_closure_ep);
    if (!cl) {
        return;
    }
    bool moving = c.door_state == DOOR_OPENING || c.door_state == DOOR_CLOSING;
    bool was_moving = cl->GetMainState() == CC::MainStateEnum::kMoving;
    chip::app::DataModel::Nullable<CC::GenericOverallTargetState> tgt;
    if (c.door_target == DOOR_OPEN || c.door_target == DOOR_CLOSED) {
        tgt.SetNonNull(CC::GenericOverallTargetState(chip::MakeOptional(MakeNullable(
            c.door_target == DOOR_OPEN ? CC::TargetPositionEnum::kMoveToFullyOpen
                                       : CC::TargetPositionEnum::kMoveToFullyClosed))));
    }
    CHIP_ERROR e[4] = {
        cl->SetOverallCurrentState(MakeNullable(closure_current(c))),
        cl->SetOverallTargetState(tgt),
        cl->SetMainState(moving ? CC::MainStateEnum::kMoving : CC::MainStateEnum::kStopped),
        was_moving && !moving ? cl->GenerateMovementCompletedEvent() : CHIP_NO_ERROR,
    };
    for (int i = 0; i < 4; i++) {
        if (e[i] != CHIP_NO_ERROR) {
            ESP_LOGW(TAG, "Closure state %d: %" CHIP_ERROR_FORMAT, i, e[i].Format());
        }
    }
}

static void sync_work(intptr_t)
{
    s_sync_pending = false;
    control_status_t c;
    control_get_status(&c);

    if (s_door_ep != kNoEndpoint) {
        uint16_t cur = (uint16_t)((100 - c.door_position) * 100);
        uint16_t tgt;
        switch (c.door_state) {
        case DOOR_OPEN: tgt = cur = kOpen; break;
        case DOOR_CLOSED: tgt = cur = kClosed; break;
        case DOOR_OPENING: tgt = kOpen; break;
        case DOOR_CLOSING: tgt = kClosed; break;
        default: tgt = cur; break; /* stopped part-way */
        }
        NPercent100ths t;
        WindowCovering::Attributes::TargetPositionLiftPercent100ths::Get(s_door_ep, t);
        if (t.IsNull() || t.Value() != tgt) {
            WindowCovering::Attributes::TargetPositionLiftPercent100ths::Set(s_door_ep, tgt);
        }
        NPercent100ths now;
        WindowCovering::Attributes::CurrentPositionLiftPercent100ths::Get(s_door_ep, now);
        if (now.IsNull() || now.Value() != cur) {
            WindowCovering::LiftPositionSet(s_door_ep, NPercent100ths(cur));
        }
    }
    if (s_closure_ep != kNoEndpoint) {
        sync_closure(c);
    }

    for (int i = 0; i < RC_CHANNELS && i < c.relay_count; i++) {
        if (s_ch_ep[i] != kNoEndpoint && s_last_on[i] != (int8_t)c.relay_on[i]) {
            s_last_on[i] = c.relay_on[i];
            esp_matter_attr_val_t v = esp_matter_bool(c.relay_on[i]);
            attribute::report(s_ch_ep[i], OnOff::Id, OnOff::Attributes::OnOff::Id, &v);
        }
    }
    s_ready = true;
}

static void on_change(void)
{
    if (s_running && !s_sync_pending.exchange(true)) {
        if (chip::DeviceLayer::PlatformMgr().ScheduleWork(sync_work, 0) != CHIP_NO_ERROR) {
            s_sync_pending = false;
        }
    }
}

/* ---------- door commands ---------- */

/* Presses the door's button for a Matter command. Returns why it was refused, or null. */
static const char *door_press(bool open)
{
    const char *why = nullptr;
    if (open && !s_allow_open) {
        why = "\"Allow open\" is off";
    } else if (control_door(open ? DOOR_CMD_OPEN : DOOR_CMD_CLOSE) != DOOR_OK) {
        why = "the relays refused it (interlock or dead time)";
    }
    if (why) {
        ESP_LOGW(TAG, "door %s from Matter refused: %s", open ? "open" : "close", why);
    } else {
        ESP_LOGI(TAG, "door %s from Matter", open ? "open" : "close");
    }
    return why;
}

/* Runs before the Window Covering cluster's handler for each door command. The cluster
 * always answers Success and ignores the delegate's result, so the button is pressed here:
 * a refusal answers Failure, so Alexa reports it didn't work, and stops the cluster
 * moving the target; otherwise the cluster sets the target and answers Success. */
static esp_err_t door_command(const chip::app::ConcreteCommandPath &path, chip::TLV::TLVReader &tlv, void *opaque)
{
    bool open;
    switch (path.mCommandId) {
    case WindowCovering::Commands::UpOrOpen::Id: open = true; break;
    case WindowCovering::Commands::DownOrClose::Id: open = false; break;
    case WindowCovering::Commands::GoToLiftPercentage::Id: {
        WindowCovering::Commands::GoToLiftPercentage::DecodableType d;
        if (chip::app::DataModel::Decode(tlv, d) != CHIP_NO_ERROR || d.liftPercent100thsValue > kClosed) {
            return ESP_OK; /* the cluster answers the bad request */
        }
        open = d.liftPercent100thsValue <= 5000;
        break;
    }
    default: return ESP_OK; /* StopMotion: the delegate */
    }
    if (!door_press(open)) {
        return ESP_OK;
    }
    auto *handler = static_cast<chip::app::CommandHandler *>(opaque);
    if (handler) {
        handler->AddStatus(path, chip::Protocols::InteractionModel::Status::Failure);
    }
    return ESP_FAIL; /* the cluster's handler doesn't run */
}

class DoorDelegate : public WindowCovering::WindowCoveringDelegate {
public:
    /* door_command has already pressed the button; report the new state. */
    CHIP_ERROR HandleMovement(WindowCovering::WindowCoveringType type) override
    {
        on_change();
        return CHIP_NO_ERROR;
    }

    CHIP_ERROR HandleStopMotion() override
    {
        ESP_LOGI(TAG, "door stop from Matter");
        control_door(DOOR_CMD_STOP);
        on_change();
        return CHIP_NO_ERROR;
    }
};

static DoorDelegate s_door_delegate;

/* The door as a Matter 1.5 Closure: MoveTo fully open or fully closed, and Stop. The
 * cluster sets MainState and the target after a Success; sync_closure then reports
 * what the door is really doing. */
class ClosureDelegate : public CC::ClosureControlClusterDelegate {
public:
    IMStatus HandleStopCommand() override
    {
        ESP_LOGI(TAG, "door stop from Matter");
        control_door(DOOR_CMD_STOP);
        on_change();
        return IMStatus::Success;
    }

    IMStatus HandleMoveToCommand(const chip::Optional<CC::TargetPositionEnum> &position, const chip::Optional<bool> &,
                                 const chip::Optional<chip::app::Clusters::Globals::ThreeLevelAutoEnum> &) override
    {
        if (!position.HasValue()) {
            return IMStatus::Success; /* latch or speed only: not features of this door */
        }
        bool open;
        switch (position.Value()) {
        case CC::TargetPositionEnum::kMoveToFullyOpen: open = true; break;
        case CC::TargetPositionEnum::kMoveToFullyClosed: open = false; break;
        default: return IMStatus::ConstraintError; /* no pedestrian, ventilation or signature positions */
        }
        if (door_press(open)) {
            return IMStatus::Failure;
        }
        on_change();
        return IMStatus::Success;
    }

    IMStatus HandleCalibrateCommand() override { return IMStatus::UnsupportedCommand; }
    bool IsReadyToMove() override { return true; }
    chip::ElapsedS GetCalibrationCountdownTime() override { return 0; }
    chip::ElapsedS GetMovingCountdownTime() override { return 0; }
    chip::ElapsedS GetWaitingForMotionCountdownTime() override { return 0; }
};

static ClosureDelegate s_closure_delegate;

/* ---------- outputs, identify, events ---------- */

static int channel_for(uint16_t ep)
{
    for (int i = 0; i < RC_CHANNELS; i++) {
        if (s_ch_ep[i] == ep) {
            return i;
        }
    }
    return -1;
}

static esp_err_t on_attribute(attribute::callback_type_t type, uint16_t ep, uint32_t cluster, uint32_t attr,
                              esp_matter_attr_val_t *val, void *priv)
{
    if (type != attribute::PRE_UPDATE || cluster != OnOff::Id || attr != OnOff::Attributes::OnOff::Id) {
        return ESP_OK;
    }
    int ch = channel_for(ep);
    if (ch < 0) {
        return ESP_OK;
    }
    if (!s_ready) {
        /* Relays stay off at power-up; the first sync reports their real state. */
        ESP_LOGI(TAG, "CH%d: start-up On/Off value ignored", ch + 1);
        return ESP_OK;
    }
    rc_settings_t s;
    settings_get(&s);
    bool on = val->val.b;
    esp_err_t e;
    if (s.relays.ch[ch].role == RC_ROLE_MOMENTARY) {
        e = on ? control_output_pulse(ch) : ESP_OK; /* turns itself off; the listener reports it */
    } else {
        e = control_output_set(ch, on);
    }
    ESP_LOGI(TAG, "CH%d %s from Matter: %s", ch + 1, on ? "on" : "off", e == ESP_OK ? "ok" : "refused");
    if (e == ESP_OK) {
        s_last_on[ch] = on;
    }
    return e;
}

static esp_err_t on_identify(identification::callback_type_t type, uint16_t ep, uint8_t effect_id,
                             uint8_t effect_variant, void *priv)
{
    if (type == identification::START || type == identification::EFFECT) {
        ESP_LOGI(TAG, "identify from Matter");
        indicators_identify();
    }
    return ESP_OK;
}

static void restart_cb(void *)
{
    esp_restart();
}

/* The last Matter app was removed (from Alexa, or on the web page): restart, so
 * Bluetooth and the pairing window are back and the door can be added again. A pairing
 * that never finished also removes its fabric, but Bluetooth is still on then. */
static bool restart_if_unpaired(void)
{
    if (!s_was_paired || chip::Server::GetInstance().GetFabricTable().FabricCount() != 0) {
        return false;
    }
    static esp_timer_handle_t t;
    if (!t) {
        const esp_timer_create_args_t a = {.callback = restart_cb, .name = "mt_restart"};
        if (esp_timer_create(&a, &t) != ESP_OK) {
            return false;
        }
        /* Long enough to answer the app (or the web page) first. */
        esp_timer_start_once(t, 3 * 1000 * 1000);
        ESP_LOGW(TAG, "no Matter apps left: restarting so the door can be paired again");
    }
    return true;
}

static void on_event(const ChipDeviceEvent *event, intptr_t)
{
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "paired with a Matter app");
        s_was_paired = true;
        on_change();
        break;
    case chip::DeviceLayer::DeviceEventType::kFabricRemoved:
        ESP_LOGI(TAG, "a Matter app was removed");
        restart_if_unpaired();
        break;
    case chip::DeviceLayer::DeviceEventType::kFailSafeTimerExpired:
        ESP_LOGW(TAG, "Matter pairing didn't finish");
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningWindowOpened:
        ESP_LOGI(TAG, "Matter pairing window open");
        break;
    case chip::DeviceLayer::DeviceEventType::kCommissioningWindowClosed:
        ESP_LOGI(TAG, "Matter pairing window closed");
        break;
    default:
        break;
    }
}

/* ---------- start ---------- */

/* ConfigurationVersion: bumped when the endpoints differ from last start. */
static uint32_t configuration_version(const rc_relays_t *r)
{
    char sig[64], old[64] = "";
    settings_exposed_signature(r, sig, sizeof(sig));
    uint32_t ver = 1;
    nvs_handle_t h;
    if (nvs_open("rc_mt", NVS_READWRITE, &h) != ESP_OK) {
        return ver;
    }
    size_t len = sizeof(old);
    nvs_get_u32(h, "cfgver", &ver);
    bool had = nvs_get_str(h, "sig", old, &len) == ESP_OK;
    if (had && strcmp(old, sig) != 0) {
        ver++;
        nvs_set_u32(h, "cfgver", ver);
    }
    if (!had || strcmp(old, sig) != 0) {
        nvs_set_str(h, "sig", sig);
        nvs_commit(h);
    }
    nvs_close(h);
    return ver;
}

static void make_codes(void)
{
    const rc_identity_t *id = identity_get();
    chip::SetupPayload p;
    p.version = 0;
    p.vendorID = CONFIG_DEVICE_VENDOR_ID;
    p.productID = CONFIG_DEVICE_PRODUCT_ID;
    p.commissioningFlow = chip::CommissioningFlow::kStandard;
    p.rendezvousInformation.SetValue(chip::RendezvousInformationFlags(chip::RendezvousInformationFlag::kBLE,
                                                                      chip::RendezvousInformationFlag::kOnNetwork));
    p.discriminator.SetLongValue(id->matter_discriminator);
    p.setUpPINCode = id->matter_passcode;
    std::string qr, manual;
    if (chip::QRCodeSetupPayloadGenerator(p).payloadBase38Representation(qr) == CHIP_NO_ERROR) {
        strlcpy(s_qr, qr.c_str(), sizeof(s_qr));
    }
    if (chip::ManualSetupPayloadGenerator(p).payloadDecimalStringRepresentation(manual) == CHIP_NO_ERROR) {
        strlcpy(s_manual, manual.c_str(), sizeof(s_manual));
    }
}

/* Matter keeps reconnecting a saved network that isn't reachable, and each attempt
 * cuts a scan short. Hand the station to the application while net scans. */
static void scan_hook(bool scanning)
{
    using namespace chip::DeviceLayer;
    PlatformMgr().LockChipStack();
    CHIP_ERROR err = ConnectivityMgr().SetWiFiStationMode(
        scanning ? ConnectivityManager::kWiFiStationMode_ApplicationControlled
                 : ConnectivityManager::kWiFiStationMode_Enabled);
    PlatformMgr().UnlockChipStack();
    if (err != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Wi-Fi station mode: %" CHIP_ERROR_FORMAT, err.Format());
    }
}

esp_err_t matter_bridge_start(void)
{
    rc_settings_t *s = (rc_settings_t *)malloc(sizeof(*s));
    if (!s) {
        return ESP_ERR_NO_MEM;
    }
    settings_get(s);
    s_allow_open = s->matter_allow_open;
    for (int i = 0; i < RC_CHANNELS; i++) {
        s_ch_ep[i] = kNoEndpoint;
        s_last_on[i] = -1;
    }

    node::config_t ncfg;
    strlcpy(ncfg.root_node.basic_information.node_label, s->name,
            sizeof(ncfg.root_node.basic_information.node_label));
    node_t *node = node::create(&ncfg, on_attribute, on_identify);
    if (!node) {
        free(s);
        return ESP_FAIL;
    }
    esp_matter_attr_val_t ver = esp_matter_uint32(configuration_version(&s->relays));
    attribute_t *ver_attr = attribute::get(0, BasicInformation::Id, BasicInformation::Attributes::ConfigurationVersion::Id);
    if (ver_attr) {
        attribute::set_val(ver_attr, &ver, false);
    } else {
        cluster::basic_information::attribute::create_configuration_version(
            cluster::get(endpoint::get(node, 0), BasicInformation::Id), ver.val.u32);
    }

    control_status_t c;
    control_get_status(&c);
    if (settings_door_enabled(&s->relays) && s->matter_type == RC_MATTER_CLOSURE) {
        /* Matter 1.5 Closure, tagged as a garage door (Closure namespace 0x44, GarageDoor 0x05). */
        endpoint::closure::config_t cc;
        cc.closure_control.feature_flags = cluster::closure_control::feature::positioning::get_id();
        cc.closure_control.delegate = &s_closure_delegate;
        endpoint_t *ep = endpoint::closure::create(node, &cc, ENDPOINT_FLAG_NONE, nullptr);
        if (ep) {
            s_closure_ep = endpoint::get_id(ep);
            cluster::descriptor::feature::tag_list::add(cluster::get(ep, Descriptor::Id));
            static chip::app::DataModel::Provider::SemanticTag garage;
            garage.namespaceID = 0x44;
            garage.tag = 0x05;
            endpoint::set_semantic_tags(ep, &garage, 1);
            CC::MatterClosureControlSetDelegate(s_closure_ep, s_closure_delegate);
            CC::MatterClosureControlSetInitialOverallCurrentState(s_closure_ep, MakeNullable(closure_current(c)));
            ESP_LOGI(TAG, "door: Matter 1.5 Closure (garage door) on endpoint %u", s_closure_ep);
        }
    } else if (settings_door_enabled(&s->relays)) {
        uint16_t pos = (uint16_t)((100 - c.door_position) * 100);
        endpoint::window_covering::config_t wc(17); /* end product: roller shutter */
        wc.window_covering.type = 6;                /* Shutter */
        wc.window_covering.config_status = 0x01 | 0x08; /* operational, lift position aware */
        wc.window_covering.delegate = &s_door_delegate;
        wc.window_covering.feature_flags = cluster::window_covering::feature::lift::get_id() |
                                           cluster::window_covering::feature::position_aware_lift::get_id();
        wc.window_covering.features.position_aware_lift.current_position_lift_percent_100ths = pos;
        wc.window_covering.features.position_aware_lift.target_position_lift_percent_100ths = pos;
        endpoint_t *ep = endpoint::window_covering::create(node, &wc, ENDPOINT_FLAG_NONE, nullptr);
        if (ep) {
            s_door_ep = endpoint::get_id(ep);
            cluster_t *cl = cluster::get(ep, WindowCovering::Id);
            const uint32_t cmds[] = {WindowCovering::Commands::UpOrOpen::Id, WindowCovering::Commands::DownOrClose::Id,
                                     WindowCovering::Commands::GoToLiftPercentage::Id};
            for (uint32_t id : cmds) {
                command_t *cmd = cl ? command::get(cl, id, COMMAND_FLAG_ACCEPTED) : nullptr;
                if (cmd) {
                    command::set_user_callback(cmd, door_command);
                } else {
                    ESP_LOGE(TAG, "door command 0x%02" PRIx32 " missing", id);
                }
            }
        }
    }
    for (int i = 0; i < RC_CHANNELS; i++) {
        rc_role_t r = s->relays.ch[i].role;
        bool on = i < c.relay_count && c.relay_on[i];
        endpoint_t *ep = nullptr;
        if (r == RC_ROLE_LIGHT) {
            endpoint::on_off_light::config_t lc;
            lc.on_off.on_off = on;
            ep = endpoint::on_off_light::create(node, &lc, ENDPOINT_FLAG_NONE, nullptr);
        } else if (r == RC_ROLE_MOMENTARY || r == RC_ROLE_SWITCH) {
            endpoint::on_off_plug_in_unit::config_t pc;
            pc.on_off.on_off = on;
            ep = endpoint::on_off_plug_in_unit::create(node, &pc, ENDPOINT_FLAG_NONE, nullptr);
        }
        if (ep) {
            s_ch_ep[i] = endpoint::get_id(ep);
        }
    }
    free(s);

    esp_matter::set_custom_commissionable_data_provider(&s_commissionable);
    esp_matter::set_custom_device_instance_info_provider(&s_device_info);
    make_codes();
    esp_err_t err = esp_matter::start(on_event);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Matter didn't start: %s", esp_err_to_name(err));
        return err;
    }
    s_running = true;
    {
        lock::ScopedChipStackLock lock(portMAX_DELAY);
        s_was_paired = chip::Server::GetInstance().GetFabricTable().FabricCount() > 0;
    }
    net_set_scan_hook(scan_hook);
    control_add_listener(on_change);
    on_change();
    ESP_LOGI(TAG, "Matter running: manual code %s", s_manual);
    return ESP_OK;
}

/* ---------- for the web page ---------- */

void matter_bridge_info(matter_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->running = s_running;
    if (!s_running) {
        return;
    }
    strlcpy(out->manual_code, s_manual, sizeof(out->manual_code));
    strlcpy(out->qr_payload, s_qr, sizeof(out->qr_payload));
    lock::ScopedChipStackLock lock(portMAX_DELAY);
    chip::Server &server = chip::Server::GetInstance();
    out->window_open = server.GetCommissioningWindowManager().IsCommissioningWindowOpen();
    for (const auto &fb : server.GetFabricTable()) {
        if (out->fabric_count >= MATTER_BRIDGE_MAX_FABRICS) {
            break;
        }
        matter_fabric_t *f = &out->fabrics[out->fabric_count++];
        f->index = fb.GetFabricIndex();
        f->vendor_id = (uint16_t)fb.GetVendorId();
        chip::CharSpan label = fb.GetFabricLabel();
        size_t n = label.size() < sizeof(f->label) - 1 ? label.size() : sizeof(f->label) - 1;
        memcpy(f->label, label.data(), n);
        f->label[n] = '\0';
    }
    out->commissioned = out->fabric_count > 0;
}

esp_err_t matter_bridge_open_window(void)
{
    if (!s_running) {
        return ESP_ERR_INVALID_STATE;
    }
    lock::ScopedChipStackLock lock(portMAX_DELAY);
    auto &mgr = chip::Server::GetInstance().GetCommissioningWindowManager();
    if (mgr.IsCommissioningWindowOpen()) {
        return ESP_OK;
    }
    /* On the network only: Bluetooth is released once the controller is paired. */
    CHIP_ERROR e = mgr.OpenBasicCommissioningWindow(chip::System::Clock::Seconds32(15 * 60),
                                                    chip::CommissioningWindowAdvertisement::kDnssdOnly);
    return e == CHIP_NO_ERROR ? ESP_OK : ESP_FAIL;
}

esp_err_t matter_bridge_remove_fabric(int fabric_index, bool *restarting)
{
    if (restarting) {
        *restarting = false;
    }
    if (!s_running || fabric_index < 1 || fabric_index > 254) {
        return ESP_ERR_NOT_FOUND;
    }
    lock::ScopedChipStackLock lock(portMAX_DELAY);
    chip::FabricTable &ft = chip::Server::GetInstance().GetFabricTable();
    if (!ft.FindFabricWithIndex((chip::FabricIndex)fabric_index)) {
        return ESP_ERR_NOT_FOUND;
    }
    if (ft.Delete((chip::FabricIndex)fabric_index) != CHIP_NO_ERROR) {
        return ESP_FAIL;
    }
    if (restarting) {
        *restarting = restart_if_unpaired();
    }
    return ESP_OK;
}

void matter_bridge_set_allow_open(bool allow)
{
    s_allow_open = allow;
}
