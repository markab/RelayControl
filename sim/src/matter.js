// Matter side, for Alexa (and Google / SmartThings). Two presentations, chosen with --matter-type:
//   window  - Window Covering (Lift, position-aware). What Alexa documents support for today.
//   closure - Matter 1.5 Closure with the GarageDoor tag. Correct semantics; ecosystem support unconfirmed.
import { CommissioningServer, Endpoint, Environment, Minutes, ServerNode, VendorId, ClosureTag } from "@matter/main";
import { DeviceCommissioner, FabricManager } from "@matter/main/protocol";
import { DescriptorServer } from "@matter/main/behaviors/descriptor";
import { WindowCoveringServer, MovementDirection } from "@matter/main/behaviors/window-covering";
import { ClosureControlServer } from "@matter/main/behaviors/closure-control";
import { WindowCovering, ClosureControl } from "@matter/main/clusters";
import { WindowCoveringDevice } from "@matter/main/devices/window-covering";
import { ClosureDevice } from "@matter/main/devices/closure";
import { StatusResponseError, Status } from "@matter/main/types";
import { DoorState } from "./door.js";

// One simulated controller per process, so the behaviours can reach the door through this.
let sim = null;

function guardOpen() {
    if (!sim.allowOpen) {
        sim.log("  [Matter] open refused: this controller is close-only for Matter/Alexa");
        throw new StatusResponseError("Opening from Matter is disabled on this controller", Status.Failure);
    }
}

// Window Covering lift: 0 = fully open, 10000 = fully closed.
const liftFromDoor = door => Math.round((100 - door.position) * 100);

class GarageWindowCoveringServer extends WindowCoveringServer.with(
    WindowCovering.Feature.Lift,
    WindowCovering.Feature.PositionAwareLift,
) {
    goToLiftPercentage({ liftPercent100thsValue }) {
        // A garage door has no partial positions: treat a percentage as open or close.
        return liftPercent100thsValue < 5000 ? this.upOrOpen() : this.downOrClose();
    }

    handleMovement(type, reversed, direction, targetPercent100ths) {
        if (direction === MovementDirection.DefinedByPosition) {
            direction = (targetPercent100ths ?? 10000) < 5000 ? MovementDirection.Open : MovementDirection.Close;
        }
        if (direction === MovementDirection.Open) {
            guardOpen();
            sim.door.command("open", "Matter");
        } else {
            sim.door.command("close", "Matter");
        }
    }

    handleStopMovement() {
        sim.door.command("stop", "Matter");
        return super.handleStopMovement();
    }
}

class GarageClosureControlServer extends ClosureControlServer.with(ClosureControl.Feature.Positioning) {
    moveTo({ position }) {
        if (position === ClosureControl.TargetPosition.MoveToFullyOpen) {
            guardOpen();
            sim.door.command("open", "Matter");
        } else if (position === ClosureControl.TargetPosition.MoveToFullyClosed) {
            sim.door.command("close", "Matter");
        } else {
            throw new StatusResponseError("Only fully open or fully closed are supported", Status.ConstraintError);
        }
    }

    stop() {
        sim.door.command("stop", "Matter");
    }
}

// matter.js logs its own copy of the pairing QR code at startup. index.js already prints it, labelled for
// Alexa, so silence this one: a third, unlabelled QR code only causes confusion.
class QuietCommissioningServer extends CommissioningServer {
    initiateCommissioning() {}
}

function closureState(door) {
    const moving = door.state === DoorState.OPENING || door.state === DoorState.CLOSING;
    let position = ClosureControl.CurrentPosition.PartiallyOpened;
    if (door.state === DoorState.CLOSED) position = ClosureControl.CurrentPosition.FullyClosed;
    if (door.state === DoorState.OPEN) position = ClosureControl.CurrentPosition.FullyOpened;
    const remaining = moving
        ? Math.ceil(((door.state === DoorState.OPENING ? 100 - door.position : door.position) / 100) * (door.travelMs / 1000))
        : null;
    return {
        mainState: moving ? ClosureControl.MainState.Moving : ClosureControl.MainState.Stopped,
        currentErrorList: door.obstruction ? [ClosureControl.ClosureError.PhysicallyBlocked] : [],
        overallCurrentState: { position, secureState: door.state === DoorState.CLOSED },
        overallTargetState: {
            position: door.target === DoorState.OPEN
                ? ClosureControl.TargetPosition.MoveToFullyOpen
                : ClosureControl.TargetPosition.MoveToFullyClosed,
        },
        countdownTime: remaining,
    };
}

export async function startMatter({ door, identity, port, netIf, type, allowOpen, version, onIdentify, log }) {
    sim = { door, allowOpen, log };
    Environment.default.vars.set("storage.path", `${identity.dir}/matter`);
    if (netIf) Environment.default.vars.set("mdns.networkInterface", netIf);
    Environment.default.vars.set("log.level", process.env.MATTER_LOG_LEVEL ?? "notice");

    const isClosure = type === "closure";
    const deviceType = isClosure
        ? ClosureDevice.with(DescriptorServer.with("TagList"), GarageClosureControlServer)
        : WindowCoveringDevice.with(GarageWindowCoveringServer);

    const node = await ServerNode.create(ServerNode.RootEndpoint.with(QuietCommissioningServer), {
        id: `relaycontrol-sim-${identity.suffix}`,
        network: { port },
        commissioning: { passcode: identity.matterPasscode, discriminator: identity.matterDiscriminator },
        productDescription: { name: identity.name, deviceType: deviceType.deviceType },
        basicInformation: {
            vendorName: "RelayControl",
            vendorId: VendorId(0xfff1), // test vendor ID: uncertified device
            productName: "RelayControl Simulator",
            productLabel: "Garage Door Controller",
            productId: 0x8001,
            nodeLabel: identity.name,
            serialNumber: `RC-SIM-${identity.suffix}`,
            uniqueId: `relaycontrol-${identity.hapUsername.replaceAll(":", "").toLowerCase()}`,
            softwareVersion: 1,
            softwareVersionString: version,
            hardwareVersion: 1,
            hardwareVersionString: "simulator",
        },
    });

    const initial = isClosure
        ? { descriptor: { tagList: [ClosureTag.GarageDoor] }, closureControl: closureState(door) }
        : {
              windowCovering: {
                  // No garage-door type exists; a roller shutter is the closest.
                  type: WindowCovering.WindowCoveringType.Shutter,
                  endProductType: WindowCovering.EndProductType.RollerShutter,
                  currentPositionLiftPercent100ths: liftFromDoor(door),
                  targetPositionLiftPercent100ths: liftFromDoor(door),
              },
          };
    const endpoint = new Endpoint(deviceType, { id: "garage", ...initial });
    await node.add(endpoint);

    endpoint.events.identify.startIdentifying.on(() => onIdentify("Matter"));

    const push = async () => {
        try {
            if (isClosure) {
                await endpoint.set({ closureControl: closureState(door) });
            } else {
                const lift = liftFromDoor(door);
                const stopped = door.state !== DoorState.OPENING && door.state !== DoorState.CLOSING;
                const target = stopped ? lift : door.target === DoorState.OPEN ? 0 : 10000;
                await endpoint.set({
                    windowCovering: { currentPositionLiftPercent100ths: lift, targetPositionLiftPercent100ths: target },
                });
            }
        } catch (e) {
            log(`  [Matter] state update failed: ${e.message}`);
        }
    };
    door.on("change", push);
    let lastPush = 0;
    door.on("progress", () => {
        if (Date.now() - lastPush > 1000) {
            lastPush = Date.now();
            push();
        }
    });

    await node.start();
    log(`Matter: advertising "${identity.name}" as ${isClosure ? "Closure (garage door)" : "Window Covering"} on port ${port}`);

    const codes = node.state.commissioning.pairingCodes;
    const fabrics = () => node.env.get(FabricManager).fabrics;
    return {
        qrPairingCode: codes.qrPairingCode,
        manualPairingCode: codes.manualPairingCode,
        commissioned: () => node.lifecycle.isCommissioned,
        info: () => ({
            commissioned: node.lifecycle.isCommissioned,
            // WindowNotOpen is 0; an unpaired device is always open for pairing.
            window_open: !node.lifecycle.isCommissioned || node.env.get(DeviceCommissioner).windowStatus !== 0,
            fabrics: fabrics().map(f => ({ index: f.fabricIndex, label: f.label, vendor_id: f.rootVendorId })),
        }),
        setAllowOpen: allow => { sim.allowOpen = allow; },
        // Multi-admin: let a second app (e.g. Google Home alongside Alexa) pair with the same codes.
        openWindow: () => node.env.get(DeviceCommissioner).allowBasicCommissioning({ timeout: Minutes(15) }),
        async removeFabric(index) {
            const f = fabrics().find(x => x.fabricIndex === index);
            if (!f) return false;
            await f.delete();
            return true;
        },
        stop: () => node.close(),
    };
}
