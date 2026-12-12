import { describe, expect, it } from "vitest";
import { normalizeCamera, normalizeObstacleTrace } from "./telemetryPerception";

describe("telemetry perception", () => {
  it("retains the latest camera frame for metadata-only updates", () => {
    const previous = normalizeCamera({
      enabled: true,
      frameDataUrl: "data:image/jpeg;base64,abc",
      frameSequence: 1,
    });
    expect(normalizeCamera({ enabled: true, frameSequence: 2 }, previous)).toMatchObject({
      frameDataUrl: "data:image/jpeg;base64,abc",
      frameSequence: 2,
    });
  });

  it("resets detection fields immediately when an object leaves the frame", () => {
    const withObject = normalizeCamera({
      enabled: true,
      width: 320,
      height: 180,
      obstacleVisible: true,
      obstacleScore: 0.94,
      obstacleOffset: -0.1,
      obstacleAngle: -0.05,
      obstacleRange: 1.4,
      detectionCount: 2158,
      frameDataUrl: "data:image/jpeg;base64,abc",
      frameSequence: 10,
    });
    const withoutObject = normalizeCamera(
      {
        enabled: true,
        obstacleVisible: false,
        frameSequence: 11,
      },
      withObject
    );
    expect(withoutObject).toMatchObject({
      obstacleVisible: false,
      obstacleScore: 0,
      obstacleOffset: 0,
      obstacleAngle: 0,
      obstacleRange: 0,
      detectionCount: 0,
      frameDataUrl: "data:image/jpeg;base64,abc",
      frameSequence: 11,
    });
  });

  it("filters invalid trace points and clamps confidence", () => {
    expect(normalizeObstacleTrace([
      { x: 1, y: 2, confidence: 4 },
      { x: "bad", y: 3 },
    ])).toEqual([{ x: 1, y: 2, confidence: 1 }]);
  });
});
