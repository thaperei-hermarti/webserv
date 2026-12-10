import sys

body = """<!DOCTYPE html>
<html>
    <head>
        <title>CGI Handler</title>
    </head>
    <body>
        <h1>Hello from Python CGI!</h1>
    </body>
</html>
"""
sys.stdout.write("Content-Type: text/html; charset=utf-8\r\n\r\n")
sys.stdout.write(body)
