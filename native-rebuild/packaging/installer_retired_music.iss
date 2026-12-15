procedure RemoveRetiredMusicRuntime;
var
  ResultCode: Integer;
begin
  if not FileExists(ExpandConstant('{app}\music-runtime.json')) then
    Exit;
  { The helper limits deletion to identified files in the former payload.
    User data and unrecognized files in the former folder are preserved. }
  try
    if not FileExists(ExpandConstant('{tmp}\LumeSetupShutdown.exe')) then
      ExtractTemporaryFile('LumeSetupShutdown.exe');
    if not Exec(ExpandConstant('{tmp}\LumeSetupShutdown.exe'),
      '--retire-music-runtime "' + ExpandConstant('{app}') + '"',
      ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, ResultCode) then
      Log('Could not launch retired music runtime cleanup.')
    else if ResultCode <> 0 then
      Log('Retired music runtime cleanup did not complete.');
  except
    Log(GetExceptionMessage);
  end;
end;
