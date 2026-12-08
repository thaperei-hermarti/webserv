print("HTTP/1.1 200 OK")
print("Content-type: text/html\r\n\r\n")
print()

print("""
        <!DOCTYPE html>
        <html>
            <head>
                <title>CGI Handler</title>
            </head>
            <body>
                <h1>Hello from Python CGI!</h1>
            </body>
        </html>
""")
