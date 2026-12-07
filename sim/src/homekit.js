// HomeKit (HAP) side: a native Garage Door Opener accessory, as the firmware will expose
// with esp-homekit-sdk. Apple Home shows a garage tile; Siri and CarPlay work with it.
import hap from "hap-nodejs";
import { join } from "node:path";
import { DoorState } from "./door.js";

const { Accessory, Categories, Characteristic, HAPStorage, Service, uuid, AccessoryEventTypes } = hap;

const CURRENT = {
    [DoorState.OPEN]: Characteristic.CurrentDoorState.OPEN,
    [DoorState.CLOSED]: Characteristic.CurrentDoorState.CLOSED,
    [DoorState.OPENING]: Characteristic.CurrentDoorState.OPENING,
    [DoorState.CLOSING]: Characteristic.CurrentDoorState.CLOSING,
    [DoorState.STOPPED]: Characteristic.CurrentDoorState.STOPPED,
};

function targetValue(door) {
    return door.target === DoorState.OPEN
        ? Characteristic.TargetDoorState.OPEN
        : Characteristic.TargetDoorState.CLOSED;
}

export async function startHomeKit({ door, identity, port, netIf, version, onIdentify, log }) {
    HAPStorage.setCustomStoragePath(join(identity.dir, "homekit"));

    const acc = new Accessory(identity.name, uuid.generate(`relaycontrol.sim.${identity.hapUsername}`));
    acc.getService(Service.AccessoryInformation)
        .setCharacteristic(Characteristic.Manufacturer, "RelayControl")
        .setCharacteristic(Characteristic.Model, "RelayControl Simulator")
        .setCharacteristic(Characteristic.SerialNumber, `RC-SIM-${identity.suffix}`)
        .setCharacteristic(Characteristic.FirmwareRevision, version);

    const svc = new Service.GarageDoorOpener(identity.name);
    svc.getCharacteristic(Characteristic.CurrentDoorState).onGet(() => CURRENT[door.state]);
    svc.getCharacteristic(Characteristic.TargetDoorState)
        .onGet(() => targetValue(door))
        .onSet(value => {
            door.command(value === Characteristic.TargetDoorState.OPEN ? "open" : "close", "HomeKit");
        });
    svc.getCharacteristic(Characteristic.ObstructionDetected).onGet(() => door.obstruction);
    acc.addService(svc);

    acc.on(AccessoryEventTypes.IDENTIFY, (paired, callback) => {
        onIdentify("HomeKit");
        callback();
    });

    door.on("change", () => {
        svc.updateCharacteristic(Characteristic.CurrentDoorState, CURRENT[door.state]);
        svc.updateCharacteristic(Characteristic.TargetDoorState, targetValue(door));
        svc.updateCharacteristic(Characteristic.ObstructionDetected, door.obstruction);
    });

    const publishInfo = {
        username: identity.hapUsername,
        pincode: identity.hapPincode,
        setupID: identity.hapSetupId,
        category: Categories.GARAGE_DOOR_OPENER,
        port,
        ...(netIf ? { bind: netIf } : {}),
    };
    await acc.publish(publishInfo);
    log(`HomeKit: advertising "${identity.name}" on port ${port}`);

    const info = () => {
        const ai = acc._accessoryInfo;
        return { paired: ai?.paired() ?? false, controllers: ai ? Object.keys(ai.pairedClients).length : 0 };
    };
    return {
        setupURI: acc.setupURI(),
        pincode: identity.hapPincode,
        paired: () => info().paired,
        info,
        // Forget every controller and advertise as unpaired again, as the firmware's
        // hap_reset_pairings() will. Restarting the server drops any open sessions.
        async reset() {
            const ai = acc._accessoryInfo;
            if (ai) {
                for (const u of Object.keys(ai.pairedClients)) delete ai.pairedClients[u];
                ai.pairedAdminClients = 0;
                ai.save();
            }
            await acc.unpublish();
            await acc.publish(publishInfo);
        },
        stop: () => acc.unpublish(),
    };
}
