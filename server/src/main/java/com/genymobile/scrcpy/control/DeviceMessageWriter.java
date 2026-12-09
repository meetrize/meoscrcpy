package com.genymobile.scrcpy.control;

import com.genymobile.scrcpy.model.DeviceApp;
import com.genymobile.scrcpy.util.Ln;
import com.genymobile.scrcpy.util.StringUtils;

import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;

public class DeviceMessageWriter {

    private static final int MESSAGE_MAX_SIZE = 1 << 18; // 256k
    public static final int CLIPBOARD_TEXT_MAX_LENGTH = MESSAGE_MAX_SIZE - 5; // type: 1 byte; length: 4 bytes
    public static final int APP_LIST_PAYLOAD_MAX_LENGTH = MESSAGE_MAX_SIZE - 5; // type: 1 byte; length: 4 bytes

    private final DataOutputStream dos;

    public DeviceMessageWriter(OutputStream rawOutputStream) {
        dos = new DataOutputStream(new BufferedOutputStream(rawOutputStream));
    }

    public void write(DeviceMessage msg) throws IOException {
        int type = msg.getType();
        dos.writeByte(type);
        switch (type) {
            case DeviceMessage.TYPE_CLIPBOARD:
                String text = msg.getText();
                byte[] raw = text.getBytes(StandardCharsets.UTF_8);
                int len = StringUtils.getUtf8TruncationIndex(raw, CLIPBOARD_TEXT_MAX_LENGTH);
                dos.writeInt(len);
                dos.write(raw, 0, len);
                break;
            case DeviceMessage.TYPE_ACK_CLIPBOARD:
                dos.writeLong(msg.getSequence());
                break;
            case DeviceMessage.TYPE_UHID_OUTPUT:
                dos.writeShort(msg.getId());
                byte[] data = msg.getData();
                dos.writeShort(data.length);
                dos.write(data);
                break;
            case DeviceMessage.TYPE_APP_LIST:
                writeAppList(msg.getApps());
                break;
            default:
                throw new ControlProtocolException("Unknown event type: " + type);
        }
        dos.flush();
    }

    private void writeAppList(List<DeviceApp> apps) throws IOException {
        ByteArrayOutputStream bos = new ByteArrayOutputStream();
        DataOutputStream payload = new DataOutputStream(bos);

        // Placeholder for count; rewritten after truncation
        payload.writeShort(0);

        int written = 0;
        for (DeviceApp app : apps) {
            byte[] packageBytes = app.getPackageName().getBytes(StandardCharsets.UTF_8);
            if (packageBytes.length > 0xFF) {
                packageBytes = java.util.Arrays.copyOf(packageBytes,
                        StringUtils.getUtf8TruncationIndex(packageBytes, 0xFF));
            }
            byte[] nameBytes = app.getName().getBytes(StandardCharsets.UTF_8);
            if (nameBytes.length > 0xFFFF) {
                nameBytes = java.util.Arrays.copyOf(nameBytes,
                        StringUtils.getUtf8TruncationIndex(nameBytes, 0xFFFF));
            }

            int entrySize = 1 + 1 + packageBytes.length + 2 + nameBytes.length;
            if (bos.size() + entrySize > APP_LIST_PAYLOAD_MAX_LENGTH) {
                Ln.w("App list truncated to " + written + " apps (payload limit)");
                break;
            }

            int flags = app.isSystem() ? DeviceMessage.APP_FLAG_SYSTEM : 0;
            payload.writeByte(flags);
            payload.writeByte(packageBytes.length);
            payload.write(packageBytes);
            payload.writeShort(nameBytes.length);
            payload.write(nameBytes);
            written++;
        }

        byte[] bytes = bos.toByteArray();
        // Rewrite count at the start of the payload
        bytes[0] = (byte) ((written >> 8) & 0xFF);
        bytes[1] = (byte) (written & 0xFF);

        dos.writeInt(bytes.length);
        dos.write(bytes);
    }
}
