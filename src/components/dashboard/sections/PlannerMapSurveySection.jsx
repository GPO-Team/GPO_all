import HelpHint from "../HelpHint";

const selectCls = "w-full rounded-xl border border-stone-300 bg-white px-3 py-2 text-sm text-stone-900 shadow-sm focus:border-sky-400 focus:outline-none focus:ring-2 focus:ring-sky-100";

export default function PlannerMapSurveySection({
  telemetry, mappingSurveyMode, mappingSurveyModes, onMappingSurveyModeChange,
  onStartMappingSurvey, onRequestMapExport, mapExportPromptOpen, onExportMapVariant, onCancelMapExport,
}) {
  const lidarCellCount = telemetry.obstacleMap?.cells?.length || 0;
  const cameraCellCount = (telemetry.cameraMap?.cells?.length || 0) + (telemetry.cameraMap?.freeCells?.length || 0);
  return (
    <div className="survey-card">
      <div className="text-xs font-semibold uppercase tracking-[0.12em]">
        Карта препятствий <HelpHint label="Карта препятствий">
        Постоянная карта строится из лидарных попаданий и рисуется поверх рабочей сетки.
        Карту и текущий след лидара можно показывать независимо друг от друга.
      </HelpHint></div>
      <label className="mt-3 block">
        <div className="mb-1 text-xs font-medium">Режим обследования</div>
        <select
          className={selectCls}
          data-testid="mapping-survey-mode"
          value={mappingSurveyMode}
          onChange={(event) => onMappingSurveyModeChange(event.target.value)}
        >
          {mappingSurveyModes.map((mode) => (
            <option key={mode.key} value={mode.key}>
              {mode.label}
            </option>
          ))}
        </select>
      </label>
      <button
        onClick={onStartMappingSurvey}
        className="ui-button ui-button-primary mt-3 w-full"
      >
        {mappingSurveyMode === "double" ? "Двойной объезд" : "Обследование карты"}
      </button>
      <button
        onClick={onRequestMapExport}
        disabled={!lidarCellCount && !cameraCellCount}
        className="ui-button ui-button-secondary mt-3 w-full"
      >
        Сохранить карту в PNG
      </button>
      {mapExportPromptOpen && (
        <div className="survey-card mt-3 text-xs">
          <div className="font-semibold">Какую карту сохранить?</div>
          <div className="mt-2 grid grid-cols-2 gap-2">
            <button
              onClick={() => onExportMapVariant?.("lidar")}
              disabled={!lidarCellCount}
              className="ui-button ui-button-secondary"
            >
              Лидар
            </button>
            <button
              onClick={() => onExportMapVariant?.("camera")}
              disabled={!cameraCellCount}
              className="ui-button ui-button-secondary"
            >
              Область обследования
            </button>
          </div>
          <button
            onClick={onCancelMapExport}
            className="ui-button ui-button-secondary mt-2 w-full"
          >
            Отмена
          </button>
        </div>
      )}
    </div>
  );
}
